"""Exercise the optional realtime endpoint with the same desktop entry points as batch ASR."""
import base64
import json
import sys
import tempfile
import threading
from http.server import HTTPServer

from desktop_flow import Service, run

try:
    from websockets.sync.server import serve
    from websockets.exceptions import ConnectionClosed
except ImportError:
    print("Realtime fixture requires the Python websockets package.")
    sys.exit(77)


class LiveService:
    def __init__(self, eleven):
        self.eleven = eleven
        self.count = 0
        self.audio = [threading.Event(), threading.Event()]
        self.committed = threading.Event()
        self.release = threading.Event()
        self.failures = []

    def handle(self, ws):
        index = self.count
        self.count += 1
        try:
            if self.eleven:
                assert ws.request.path == ("/v1/speech-to-text/realtime?model_id=scribe_v3_live"
                                           "&audio_format=pcm_16000&commit_strategy=manual&no_verbatim=false&multilang_mode=true")
                assert ws.request.headers["xi-api-key"] == "scribe-fixture" and "api-key" not in ws.request.headers
            else:
                assert ws.request.path == "/mai/v1/realtime?intent=transcription" and "xi-api-key" not in ws.request.headers
            if index >= 2:  # Broken realtime service must use the full WAV fallback.
                if self.eleven:
                    ws.send(json.dumps({"message_type": "quota_exceeded", "error": "fixture quota"}))
                ws.close()
                return
            if self.eleven:
                ws.send('{"message_type":"session_started"}')
            else:
                ws.send('{"type":"session.created"}')
                update = json.loads(ws.recv(timeout=5))
                assert update["type"] == "session.update"
                audio = update["session"]["audio"]["input"]
                assert audio == {"transcription": {"model": "test-deployment"}, "turn_detection": None,
                                 "format": {"type": "audio/pcm", "rate": 16000}}
                ws.send('{"type":"session.updated"}')
            append = json.loads(ws.recv(timeout=5))
            if self.eleven:
                assert append["message_type"] == "input_audio_chunk" and append["sample_rate"] == 16000 and not append.get("commit")
            else:
                assert append["type"] == "input_audio_buffer.append"
            assert base64.b64decode(append["audio_base_64" if self.eleven else "audio"], validate=True) == (1638).to_bytes(2, "little") * 3200
            self.audio[index].set()
            if self.eleven:
                ws.send(json.dumps({"message_type": "committed_transcript", "text": "换到"}))
                ws.send(json.dumps({"message_type": "partial_transcript", "text": "旧的临时字幕"}))
                ws.send(json.dumps({"message_type": "partial_transcript", "text": "实时字幕"}))
            else:
                ws.send(json.dumps({"type": "conversation.item.input_audio_transcription.delta", "delta": "实时"}))
                ws.send(json.dumps({"type": "conversation.item.input_audio_transcription.intermediate", "intermediate": "字幕"}))
            message = json.loads(ws.recv(timeout=10))
            assert index == 1
            if self.eleven:
                assert message["message_type"] == "input_audio_chunk" and message["commit"] and message["audio_base_64"] == ""
            else:
                assert message["type"] == "input_audio_buffer.commit"
            self.committed.set()
            assert self.release.wait(5)
            final = ({"message_type": "committed_transcript", "text": "欧朋。"} if self.eleven else
                     {"type": "conversation.item.input_audio_transcription.completed", "transcript": "换到欧朋。"})
            ws.send(json.dumps(final))
            try:
                ws.recv(timeout=5)
                raise AssertionError("audio received after final commit")
            except ConnectionClosed:
                pass
        except ConnectionClosed:
            if index != 0:
                self.failures.append("unexpected close")
        except Exception as exc:
            self.failures.append(repr(exc))


if __name__ == "__main__":
    live = LiveService("--elevenlabs" in sys.argv)
    with serve(live.handle, "127.0.0.1", 0) as websocket, HTTPServer(("127.0.0.1", 0), Service) as http:
        live.base = f"http://127.0.0.1:{websocket.socket.getsockname()[1]}" + ("/v1" if live.eleven else "/mai/v1")
        threading.Thread(target=websocket.serve_forever, daemon=True).start()
        threading.Thread(target=http.serve_forever, daemon=True).start()
        try:
            with tempfile.TemporaryDirectory() as profile:
                run(sys.argv[1], http, profile, live)
        finally:
            websocket.shutdown()
            http.shutdown()
            if live.failures:
                raise AssertionError(live.failures)
