# DLL backend 契約の参照先

`body` は操作に対応する backend の JSON を指定します。Hermit の field、競合検証、出力変換は [操作リファレンス](DLL_OPERATION_REFERENCE.md) と [管理 action](DLL_ACTION_REFERENCE.md) を参照してください。上流の必須 field、モデル固有 option、応答 schema は次の公式資料で確認してください。

| backend | 上流 API | 版と利用条件 |
| --- | --- | --- |
| ollama | [API](https://docs.ollama.com/api)、[generate](https://docs.ollama.com/api/generate) | API docs の現行版。cloud 機能は認証と接続先に依存します。 |
| llama-cpp | [llama-server API](https://github.com/ggml-org/llama.cpp/blob/master/tools/server/README.md) | master の仕様。router、slots、metrics は server 起動設定に依存します。 |
| vllm | [OpenAI-compatible server](https://docs.vllm.ai/en/latest/serving/online_serving/openai_compatible_server/)、[Speech-to-Text](https://docs.vllm.ai/en/latest/serving/online_serving/speech_to_text/) | latest の仕様。対応 model、frontend、起動 flag に依存します。 |
| lm-studio | [OpenAI compatibility](https://lmstudio.ai/docs/developer/openai-compat)、[Developer API](https://lmstudio.ai/docs/developer) | 現行 docs。native REST と OpenAI-compatible API の版を区別してください。 |
| text-generation-webui | [textgen API 実装](https://github.com/oobabooga/textgen/tree/main/modules/api) | main の schema。server の API 有効化と導入版に依存します。 |
| koboldcpp | [KoboldCpp wiki](https://github.com/LostRuins/koboldcpp/wiki)、[server 実装](https://github.com/LostRuins/koboldcpp/blob/concedo/koboldcpp.py) | 導入版の route と有効機能を確認してください。 |
| comfyui | [Server routes](https://docs.comfy.org/development/comfyui-server/comms_routes)、[server 実装](https://github.com/Comfy-Org/ComfyUI/blob/master/server.py) | master の仕様。custom node と optional Asset API は導入版に依存します。 |
| stable-diffusion-webui | [API wiki](https://github.com/AUTOMATIC1111/stable-diffusion-webui/wiki/API)、[API 実装](https://github.com/AUTOMATIC1111/stable-diffusion-webui/blob/master/modules/api/api.py) | 導入 server の `/openapi.json` で schema を確認できます。UI 内部 API と Gradio は版に依存します。 |
| style-bert-vits2 | [FastAPI server](https://github.com/litagin02/Style-Bert-VITS2/blob/master/server_fastapi.py) | master の仕様。導入 server の `/docs` と `/openapi.json` を確認してください。 |

Hermit は backend のリリースを固定しません。上記の可変参照は導入済み server との互換性を保証しません。API ごとの確認版と起動条件は [Web API 対応台帳](BACKEND_WEB_API_COVERAGE.md) に記録されています。実 server の互換性はその版で確認してください。
