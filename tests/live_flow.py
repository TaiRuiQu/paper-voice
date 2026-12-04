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
    def __init__(self):
        self.count = 0
        self.audio = [threading.Event(), threading.Event()]
        self.committed = threading.Event()
        self.release = threading.Event()
        self.failures = []

    def handle(self, ws):
        index = self.count
        self.count += 1
        try:
            assert ws.request.path == ("/v1/speech-to-text/realtime?model_id=scribe_v3_live"
                                       "&audio_format=pcm_16000&commit_strategy=manual&no_verbatim=false&multilang_mode=true")
            assert ws.request.headers["xi-api-key"] == "scribe-fixture" and "api-key" not in ws.request.headers
            if index >= 2:  # Broken realtime service must use the full WAV fallback.
                ws.send(json.dumps({"message_type": "quota_exceeded", "error": "fixture quota"}))
                ws.close()
                return
            ws.send('{"message_type":"session_started"}')
            append = json.loads(ws.recv(timeout=5))
            assert append["message_type"] == "input_audio_chunk" and append["sample_rate"] == 16000 and not append.get("commit")
            assert base64.b64decode(append["audio_base_64"], validate=True) == (1638).to_bytes(2, "little") * 3200
            self.audio[index].set()
            ws.send(json.dumps({"message_type": "committed_transcript", "text": "换到"}))
            ws.send(json.dumps({"message_type": "partial_transcript", "text": "旧的临时字幕"}))
            ws.send(json.dumps({"message_type": "partial_transcript", "text": "实时字幕"}))
            message = json.loads(ws.recv(timeout=10))
            assert index == 1
            assert message["message_type"] == "input_audio_chunk" and message["commit"] and message["audio_base_64"] == ""
            self.committed.set()
            assert self.release.wait(5)
            final = {"message_type": "committed_transcript", "text": "欧朋。"}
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
    live = LiveService()
    with serve(live.handle, "127.0.0.1", 0) as websocket, HTTPServer(("127.0.0.1", 0), Service) as http:
        live.base = f"http://127.0.0.1:{websocket.socket.getsockname()[1]}/v1"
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
