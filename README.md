# Paper Voice

Windows 10/11 x64 原生托盘听写工具。按下并松开 **右 Ctrl + 右 Shift** 开始录音，再按一次结束。录音条左侧的 **×** 取消，右侧的 **✓** 转录并写入。中间的波形反映麦克风音量。等待转录和重写时，状态文字旁会显示旋转动画。

## 第一次使用

1. 从 [Releases](https://github.com/TaiRuiQu/paper-voice/releases/latest) 下载并打开 `PaperVoice.exe`（自行构建时为 `dist/PaperVoice.exe`）。首次启动会显示设置。以后可双击系统托盘图标打开。
2. 在「转录」页填写服务地址、API 密钥和转录模型。在「重写」页设置校对服务和推理强度。推理强度留空时不发送，沿用模型自己的设置；重写太慢时可填 `low`、`minimal` 或 `none`（需模型支持，原样经 `reasoning_effort` 参数发送）。重写模型会根据当前应用、输入框内容和口述本身自动判断场景：聊天、评论等日常场景标点从简，文档、邮件等专业场景使用规范标点，并可修正原有列表的 Markdown 排版。两种场景都保留口述措辞和顺序。两个服务地址默认都是 `https://openrouter.ai/api/v1`。使用同一地址时，重写密钥留空即可复用转录密钥。
3. 点击保存，在任意可编辑输入框放好光标，按快捷键说话。例如，“周三开会，啊不对，周四，带上 OpenRouter 的文档。”
4. 在「偏好」中可更换快捷键、切换 3 秒或 5 秒修订学习、控制上传的上下文。录音和阶段提示的胶囊本体固定为 140 × 35 个屏幕物理像素，独立阴影位于框外。浮条跟随 Windows 应用主题。录音使用 Windows 默认输入设备，单次最多五分钟，到时自动转录。

服务地址需要包含版本前缀，例如 `https://openrouter.ai/api/v1` 或 `http://127.0.0.1:8000/v1`。软件会分别追加 `/audio/transcriptions` 和 `/chat/completions`。例如，可以把转录指向本机 OpenAI 兼容的 ASR 服务，把重写指向 OpenRouter。每个服务使用自己目录里的模型 ID；OpenRouter 模型通常带供应商前缀。不同地址的密钥独立保存。旧版单一服务地址会自动用于两页。

## 实时转写

在「实时」页勾选「实时转写」，选择服务并保存。两家的连接设置和密钥分别保存，可以来回切换。

- **ElevenLabs Scribe v3 Live** 已预填服务地址 `https://api.elevenlabs.io/v1`，填入 ElevenLabs API 密钥即可使用 `scribe_v3_live`。录音时开启多语言识别，保留口头停顿词和自我更正。[ElevenLabs 实时转录接口](https://elevenlabs.io/docs/api-reference/speech-to-text/v-1-speech-to-text-realtime)
- **Microsoft Azure MAI** 使用 `https://<资源名>.services.ai.azure.com/mai/v1`、该资源的 API 密钥和流式模型的部署名称。支持同一 WebSocket 协议的本机服务也可使用。已有实时设置会继续使用此选项。[微软实时转写接口](https://learn.microsoft.com/en-us/azure/ai-services/speech-service/mai-transcribe-2-streaming-realtime)

启用后，录音期间会分块发送麦克风音频，浮条上方显示临时字幕。确认后使用服务返回的最终稿进行校对。若实时服务中断或未能返回最终稿，程序会将保留的整段录音发给「转录」页的服务。「最近一次听写」会标明使用的模型及是否发生回退。取消会关闭实时会话并丢弃本次结果，已发送的音频可能已经被实时服务处理。

## 文字与词典

浮条状态文字使用华为 HarmonyOS Sans SC Medium，以 14 像素显示。EXE 内嵌的是用原版字体绘制的完整状态短语图像。维护者修改提示词后，可用 Pillow 和原版字体重新运行 `python tools/render_hud_labels.py <Medium.ttf 的路径>`。

- 校对时采用明确改口后的说法，删去明显说岔后重说的残词和句首、句中只用来停顿的“嗯”“呃”“啊”；句末语气词保留。例如，“嗯，我想，呃，把合、合同发给你”整理为“我想把合同发给你”。“周三，啊不对，周四开会”采用“周四开会”，“周三还是周四开会”保留两个选项。连续重复的字词只留一次，例如“但是啊，但是时间不够”整理为“但是时间不够”；“好好好”“对对对”这类常见叠用和只说一次的连接词保留。表达态度的“好啊”、粗口、口头禅和引用的原话均保留。口语倒装句会调回正常语序，例如“吃了吗你”整理为“你吃了吗”，引用的原话和有意的修辞倒装不动。整段只有语气词或口误时不写入任何内容。相邻分句重复说出同一主语时，只保留第一次，后面的承前省略。例如，“我今天去了公司，我把报告写完了”整理为“我今天去了公司，把报告写完了”；主语不同、对比强调或省略后会引起歧义时保留原样。其余内容只修正格式和有充分依据的识别错误。
- 带单位的度量、时间、日期、金额、百分比、编号和数学表达式使用阿拉伯数字，例如“三点半”写“3 点半”，“五十倍的根号二减去二分之根号三”写“50√2 - √3/2”。口语量词（“一个人”“两天”）、成语、专名、星期和农历保持汉字。
- 专业场景的完整句子使用句末标点；日常场景下整段只有一句话时，句末不加标点。只说短语、名称、标题或列表项时，两种场景都不补句末标点。口述“第一……第二……”时每项单独一行，专业场景写成 Markdown 有序列表。
- 中文句子用全角标点，整句英文用半角标点。中文与英文、数字之间加半角空格，例如“用 iPhone 拍了 3 张照片”；网址、邮箱、路径、代码、@用户名、#话题、版本号内部和 %、° 前不加。英文按语法规范大写，专有名词按官方拼写。中文一律输出简体字。
- 开始录音时只识别目标控件和密码框标记。确认停录后才读取窗口标题、输入框正文和选区，按偏好把上下文随原稿交给重写模型。校对完成后，文字写入当前光标或替换当前选区。等待时可以继续编辑，也可以切换输入框或窗口。写入失败时会提示「已留文字」，可从托盘菜单「最近一次听写」复制结果。重写失败时也可以找回转录原稿。
- 录音时将各个活动播放设备的音量调至原音量设置的四分之一。确认、取消、到达时限或正常退出时恢复原音量。录音中手动调过的设备会保留调整后的音量。
- 支持标准 Windows 编辑框以及通过 UI Automation 提供可访问性信息的应用。部分自绘控件、管理员权限窗口或远程桌面内的输入框可能需要手动复制。程序不会主动切回旧窗口。
- 「个人词典」支持手动增删。写入后，程序先定位本次插入的文字，再于设定时间复读同一输入框。模型从修改前后的听写片段里挑选专名，程序检查新拼写确实出现在修改后的片段中，再去重写入词典。字段过长、切换目标或无法可靠定位时跳过学习。
- 默认通过转录请求的 `prompt` 传入近期词条。支持原生关键词偏置的转录模型可以选择 `keyterms[]`。不支持词表的模型可以选「仅在重写时使用」。[OpenRouter 转录参数](https://openrouter.ai/docs/guides/overview/multimodal/stt)

## 模型怎么选

| 使用场景 | 转录模型 | 重写模型 |
| --- | --- | --- |
| 日常中文夹英文、产品名和技术名词 | `openai/gpt-4o-transcribe` | `openai/gpt-5.4-mini` |
| 高频短句，优先缩短等待 | `openai/whisper-large-v3-turbo` | `openai/gpt-4.1-mini` |
| 较长口述、反复修正、结构复杂 | `openai/gpt-4o-transcribe` | `openai/gpt-5.5` |

第一组是默认值。第二组适合拿自己的短句对比响应速度。遇到专业名词被听错时，优先检查转录模型和个人词典。实际延迟与中文准确率受录音和供应商影响。[GPT-4o Transcribe](https://openrouter.ai/openai/gpt-4o-transcribe) · [Whisper Large V3 Turbo](https://openrouter.ai/openai/whisper-large-v3-turbo) · [GPT-5.4 Mini](https://openrouter.ai/openai/gpt-5.4-mini) · [GPT-4.1 Mini](https://openrouter.ai/openai/gpt-4.1-mini) · [GPT-5.5](https://openrouter.ai/openai/gpt-5.5)

## 数据存放

录音只保留在内存中。默认在停录后以 16 kHz 单声道 PCM WAV 发送给转录服务。实时模式会在录音期间发送 16 kHz 单声道 PCM 音频。重写服务会收到原稿、词典和启用的上下文。当前应用与输入框、其他窗口标题分别有开关。修订学习单独控制。识别到密码控件时会跳过本次处理。模型服务的数据保留政策由所选服务商决定。

设置和词典位于 `%LOCALAPPDATA%\PaperVoice\settings.json`。API 密钥通过 Windows DPAPI 绑定当前用户加密。最近一次听写只保存在本次进程内存中。普通 Win32 编辑框直接写入。其他应用使用 Ctrl+V，程序会尽量备份剪贴板并在约 0.9 秒后恢复，期间用户新复制的内容优先保留。剪贴板原内容无法完整备份时仍会尝试粘贴，听写结果会留在剪贴板上。

## 从源码构建

需要 MSVC 的桌面 C++ 工具、Windows SDK 和 CMake 3.24 或更高版本。发布版静态链接 C++ 运行库，使用系统提供的 Win32、WinMM、WinHTTP、UI Automation 和 GDI+。

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

生成文件为 `build/Release/PaperVoice.exe`。Python 3 可用于本机 HTTP 集成测试。启用 `-DPAPERVOICE_DESKTOP_TEST=ON` 可额外测试真实 Windows 编辑框、确认和取消按钮、焦点切换和修订学习。安装 Python 的 `websockets` 包后还会测试实时转写、字幕及断线回退。桌面测试会短暂打开并聚焦自己的测试窗口，使用合成音频及本机模拟服务。

## Typeless 功能对照

本版支持个人词典和口述文本校对。后续可以加入两个独立模式：选中文字后说“缩短一点”来替换选区，以及指定输出语言进行口述翻译。[Typeless 产品介绍](https://www.typeless.com/) · [官方听写指南](https://www.typeless.com/help/quickstart/dictate)
