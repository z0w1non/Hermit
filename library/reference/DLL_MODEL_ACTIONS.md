# DLL モデルと管理操作の action

JSON の `operation` と `action` を指定します。以下の `body` は JSON object です。C++ では `body_json` に JSON 文を渡します。管理操作は server の状態を変更する場合があります。

## model

| backend | action | 入力 |
| --- | --- | --- |
| ollama | create | body.model に非空の名前。その他の作成設定は上流の仕様に従います。 |
| ollama | copy | body.source と destination に非空の名前。 |
| ollama | delete、pull、push | body.model に非空の名前。転送は server 側で実行されます。 |
| llama-cpp | load、unload | model に router のモデル名。 |
| llama-cpp | download | body.model に名前、任意の sidecars に mmproj、mtp、dflash、eagle3、dspark の配列。top-level model は指定できません。 |
| llama-cpp | delete | model に名前、任意の body.sidecar に削除する sidecar。 |
| lm-studio | load、download | body.model に非空のモデル ID。追加設定は上流 API に従います。 |
| lm-studio | unload | body.instance_id に非空の instance ID。 |
| lm-studio | download-status | body.job_id のみを指定します。 |
| text-generation-webui | load | body.model_name に非空の名前。任意の args は object、instruction_template と instruction_template_str は文字列。 |
| text-generation-webui | unload | 現在のモデルを unload します。 |

## lora と管理

| operation | backend と action | 入力 |
| --- | --- | --- |
| lora | llama-cpp、set | body に LoRA 設定の JSON 配列。 |
| lora | text-generation-webui、load / unload | load は body.lora_names の文字列配列を指定。 |
| lora | vllm、load / unload / sagemaker-load / sagemaker-unload | body.lora_name が必須。load は lora_path も必須。load_inplace と is_3d_lora は任意の boolean。 |
| admin-state | koboldcpp、check / save / load / clear | api_key が必須。save と load は body.slot に非負整数。check と clear は body を指定しません。 |
| kc-generation | koboldcpp、check / abort / logprobs | check と logprobs は body を省略するか、body.genkey に非空文字列を指定。abort は生成を停止します。 |
| server-feature | koboldcpp、shared-story-status / shared-story-get / shared-story-set / server-saves-list / server-saves-load / server-saves-save / server-shutdown | load は body.slot、save は slot、format、title、data の文字列を指定。shared-story-set の body は server の multiplayer 契約に従います。 |
| slot | llama-cpp、save / restore / erase | parameters.slot_id に非負整数。save と restore は parameters.slot_file に server 側の名前。 |
| gradio | stable-diffusion-webui、gradio / gradio-call | body に入力配列。callback が必須です。parameters.gradio_fn_index または gradio_api_name を指定できます。 |

vLLM の server-action は [操作リファレンス](DLL_OPERATION_REFERENCE.md#管理-action) の action 一覧を使用します。各 action の body と parameters は [上流 API](DLL_BACKEND_CONTRACTS.md) の起動条件と合わせて確認してください。ComfyUI と Stable Diffusion の action は [管理 action リファレンス](DLL_ACTION_REFERENCE.md) を参照してください。
