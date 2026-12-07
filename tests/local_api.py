"""Verify the native client's actual wire format with a loopback server."""
import io
import json
import subprocess
import sys
import threading
import wave
from email import policy
from email.parser import BytesParser
from http.server import BaseHTTPRequestHandler, HTTPServer


class Fixture(BaseHTTPRequestHandler):
    stages = []
    failures = []

    def log_message(self, *args):
        pass

    def do_POST(self):
        try:
            body = self.rfile.read(int(self.headers["Content-Length"]))
            status, response = self.check_request(body)
        except Exception as error:
            self.failures.append(repr(error))
            status, response = 500, {"error": "fixture assertion failed"}
        data = json.dumps(response, ensure_ascii=False).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def check_request(self, body):
        if self.server.task == "asr" and self.path.startswith("/speechtotext/"):
            assert self.path == "/speechtotext/transcriptions:transcribe?api-version=2025-10-15"
            assert "Authorization" not in self.headers
            subscription_key = self.headers["Ocp-Apim-Subscription-Key"]
            if subscription_key == "bad-key":
                self.stages.append("azure-error")
                return 401, {}
            assert subscription_key == "azure-test-token"
            packet = BytesParser(policy=policy.default).parsebytes(
                f"Content-Type: {self.headers['Content-Type']}\r\n\r\n".encode() + body)
            form = {part.get_param("name", header="content-disposition"): part.get_payload(decode=True)
                    for part in packet.iter_parts()}
            assert set(form) == {"audio", "definition"}
            with wave.open(io.BytesIO(form["audio"]), "rb") as audio:
                assert (audio.getnchannels(), audio.getframerate(), audio.getsampwidth(), audio.getnframes()) == (1, 16000, 2, 3200)
            definition = json.loads(form["definition"])
            if "enhancedMode" in definition:
                assert definition["enhancedMode"] == {"enabled": True, "model": "MAI-Transcribe-2.5"}
                assert definition["locales"] == ["zh"] and definition["phraseList"] == {"phrases": ["OpenRouter"]}
                self.stages.append("azure-mai")
            else:
                assert "locales" not in definition and "phraseList" not in definition
                self.stages.append("azure-standard")
            return 200, {"combinedPhrases": [{"channel": 0, "text": "周四去开会。"}],
                         "phrases": [{"text": "Should not be included"}]}
        if self.server.task == "asr":
            assert self.path == "/v1/audio/transcriptions"
            assert self.headers["Authorization"] == "Bearer asr-test-token"
            packet = BytesParser(policy=policy.default).parsebytes(
                f"Content-Type: {self.headers['Content-Type']}\r\n\r\n".encode() + body)
            form = {part.get_param("name", header="content-disposition"): part.get_payload(decode=True)
                    for part in packet.iter_parts()}
            if form["model"] == b"fail":
                self.stages.append("error")
                return 401, {}
            assert form["model"] == b"openai/gpt-4o-transcribe"
            with wave.open(io.BytesIO(form["file"]), "rb") as audio:
                assert (audio.getnchannels(), audio.getframerate(), audio.getsampwidth(), audio.getnframes()) == (1, 16000, 2, 3200)
            field = "prompt" if "prompt" in form else "keyterms[]" if "keyterms[]" in form else ""
            if field:
                assert form[field] == b"OpenRouter"
            self.stages.append("audio:" + field)
            return 200, {"text": "周三，不对，周四开会。"}
        if self.path == "/v1/models/gemini-test:generateContent":
            assert self.headers["x-goog-api-key"] == "llm-test-token" and "Authorization" not in self.headers
            request = json.loads(body)
            assert "以键盘打字为准" in request["systemInstruction"]["parts"][0]["text"]
            assert request["serviceTier"] == "priority"
            assert request["generationConfig"] == {"thinkingConfig": {"thinkingLevel": "low"}}
            assert json.loads(request["contents"][0]["parts"][0]["text"])["dictation"] == "周三，不对，周四开会。"
            self.stages.append("gemini")
            return 200, {"candidates": [{"content": {"parts": [{"text": "思考", "thought": True}, {"text": "周四开会。"}]},
                                         "finishReason": "STOP"}]}
        if self.path == "/v1/messages":
            assert self.headers["x-api-key"] == "llm-test-token" and "Authorization" not in self.headers
            assert self.headers["anthropic-version"] == "2023-06-01"
            request = json.loads(body)
            assert request["model"] == "claude-test" and request["max_tokens"] > 0
            assert request["speed"] == "fast"
            assert request["output_config"] == {"effort": "low"}
            (system,) = request["system"]
            assert system["cache_control"] == {"type": "ephemeral"} and "以键盘打字为准" in system["text"]
            (message,) = request["messages"]
            assert message["role"] == "user" and json.loads(message["content"])["dictation"] == "周三，不对，周四开会。"
            self.stages.append("anthropic")
            return 200, {"content": [{"type": "thinking", "thinking": ""}, {"type": "text", "text": "周四开会。"}],
                         "stop_reason": "end_turn"}
        assert self.path == "/v1/chat/completions"
        assert self.headers["Authorization"] == "Bearer llm-test-token"
        request = json.loads(body)
        assert request["model"] == "openai/gpt-6-luna"
        system, message = request["messages"]
        assert system["role"] == "system" and message["role"] == "user"
        data = json.loads(message["content"])
        prompt = system["content"]
        if isinstance(prompt, list):
            (block,) = prompt
            assert block["type"] == "text" and block["cache_control"] == {"type": "ephemeral"}
            prompt = block["text"]
        if "corrected" in data:
            assert "service_tier" not in request
            assert data == {"original": "欧朋路由", "corrected": "OpenRouter"}
            self.stages.append("learn")
            content = '["OpenRouter","made-up"]'
        else:
            if data["dictation"] == "上游出错":
                self.stages.append("provider_error")
                return 200, {"error": {"message": "fixture upstream error", "code": 502}}
            if data["dictation"] == "没有文字":
                self.stages.append("null_content")
                return 200, {"choices": [{"message": {"content": None}, "finish_reason": None}]}
            if data["dictation"] == "呃，嗯":
                self.stages.append("empty")
                return 200, {"choices": [{"message": {"content": ""}, "finish_reason": "stop"}]}
            assert data["dictation"] == "周三，不对，周四开会。" and data["dictionary"] == ["OpenRouter"]
            # One prompt for both scenes; the model picks the scene from context.
            for rule in ("只修正格式问题", "语音识别错误", "保留措辞", "段落结构", "以最后明确的说法为准",
                         "「周三，啊不对，周四开会」输出「周四开会」", "「周三还是周四开会」保留两个选项",
                         "「把合、合同发给我」输出「把合同发给我」", "删去句首和句中只用来停顿或占位的语气词",
                         "句末语气词保留", "引用或正在讨论的字词", "不确定就保留原文",
                         "「但是啊，但是时间不够」输出「但是时间不够」", "常见的习惯叠用保留原样",
                         "没有重复的连接词按原话保留", "粗口和口头禅按原话保留",
                         "带单位的度量、时间、日期、金额、百分比、编号和序号改成阿拉伯数字",
                         "「三点半」写「3 点半」", "口语量词", "「周三」「初一」",
                         "五十倍的根号二减去二分之根号三", "输出「50√2 - √3/2」", "根号用 √",
                         "口语倒装句改成正常语序", "「吃了吗你」输出「你吃了吗」", "拿不准是不是倒装时不调整",
                         "省略重复主语", "后面的相同主语承前省略", "主语不同", "省略后主语不明",
                         "拿不准主语是否相同", "只按第 1 节调整口语倒装、按第 2 节省略重复主语",
                         "判断第 5 节的场景",
                         "日常场景", "标点从简", "整段口述只有一句话", "句末都不加", "专业场景",
                         "只是一个短语、名称、标题、列表项", "Markdown 有序列表", "用全角中文标点",
                         "中文与英文、中文与阿拉伯数字之间加一个半角空格", "「用 iPhone 拍了 3 张照片」",
                         "网址、邮箱、文件路径、代码和命令", "专有名词按其官方拼写和大小写",
                         "中文一律输出简体字", "不加引号、代码块、前缀或说明", "输出空字符串",
                         "以键盘打字为准，不以书面语为准", "以这个打字版本为准",
                         "键盘打字同样会有连接词", "只删「因为实时说话才产生、打字时不会打出来」的成分",
                         "不是穷举", "依据只能是「打字时会不会出现」", "宁可多留一个停顿词",
                         "不覆盖第 4–6 节", "也禁止把口语提升为书面语",
                         "第 0 节允许的口误删除不受此限", "第 1、2 节未列出的同类口误按第 0 节处理"):
                assert rule in prompt, rule
            assert "线索不足" not in prompt
            if "app" in data:
                assert "service_tier" not in request
                assert "reasoning_effort" not in request and isinstance(system["content"], str)
                assert data["app"] == "editor.exe" and data["visible_window_titles"] == ["日历"] and data["nearby_text"] == "周报"
                assert data["recent_dictations"] == ["上周的周报已发"]
                self.stages.append("rewrite")
            else:
                assert request["service_tier"] == "priority"
                assert request["reasoning_effort"] == "low" and isinstance(system["content"], list)
                assert set(data) == {"dictation", "dictionary"}
                self.stages.append("no_context")
            content = "周四开会。"
        return 200, {"choices": [{"message": {"content": content}, "finish_reason": "stop"}]}


if __name__ == "__main__":
    with HTTPServer(("127.0.0.1", 0), Fixture) as asr, HTTPServer(("127.0.0.1", 0), Fixture) as llm:
        asr.task, llm.task = "asr", "llm"
        for server in (asr, llm):
            threading.Thread(target=server.serve_forever, daemon=True).start()
        try:
            subprocess.run([sys.argv[1], *(f"http://127.0.0.1:{server.server_port}/v1/" for server in (asr, llm))], check=True, timeout=30)
        finally:
            asr.shutdown()
            llm.shutdown()
    assert not Fixture.failures, Fixture.failures
    assert Fixture.stages == ["audio:prompt", "rewrite", "learn", "no_context", "empty", "provider_error", "null_content", "audio:keyterms[]", "audio:", "error", "azure-mai", "azure-standard", "azure-error", "gemini", "anthropic"], Fixture.stages
