# DLL 管理 action リファレンス

JSON の operation に以下の名前、action に表の値を指定します。CLI のファイル指定は DLL では media と parameters の参照を使用します。body は JSON 値です。結果は LibraryResult.data または C ABI の data として受け取ります。

ComfyUI の prefix は parameters.prefix で legacy（既定）または api を指定します。api は対象 route に /api を付けます。asset API は server の対応状況に依存します。

## comfy

| action | 入力・動作 |
| --- | --- |
| `deploy-summary` | GET /api/deploy/summary。custom_nodes と models の件数を取得。 |
| `deploy-bundle` | POST /api/deploy/bundle。body に任意の workflow object と name を指定。認証は headers の Authorization Bearer または X-API-Key。cloud に bundle を作成。 |
| `chat-files` | GET /chat/files。chat extension の状態名一覧を取得。body は指定しません。 |
| `chat-create` | POST /chat/files。body.filename で状態を作成。 |
| `chat-history` | GET /chat/history。body.filename を query に指定。 |
| `chat-waiting` | GET /chat/waiting。body.client_id を query に指定。 |
| `chat-input` | POST /chat/input。body に prompt_id、request_id、client_id、text を指定。 |
| `chat-reset` | POST /chat/reset。body.filename の状態ファイルを削除。 |
| `queue` | ComfyUI の `GET /queue` で実行中・待機中の queue を取得 |
| `queue-update` | body に clear または delete を含む非空 object を指定。POST /queue。 |
| `history` | body の整数 max_items、offset を query に指定。GET /history の JSON。 |
| `history-item` | parameters.prompt_id を指定。GET /history/{prompt_id} の JSON。 |
| `history-update` | body に clear の boolean または delete の ID 配列を指定。POST /history。 |
| `interrupt` | ComfyUI の `POST /interrupt` で実行中処理を停止 |
| `free` | ComfyUI の `POST /free` で指定モデルを unload、memory を解放 |
| `object-info` | ComfyUI の `GET /object_info` または `GET /object_info/{node_class}` で node schema を取得 |
| `subgraphs` | `GET /global_subgraphs` で blueprint / custom-node subgraph index を取得 |
| `subgraph` | `parameters.subgraph_id` に指定した ID の `GET /global_subgraphs/{id}` detail を取得。存在しない ID の response は JSON null |
| `node-replacements` | `GET /node_replacements` で node replacement mappings を取得 |
| `models` | ComfyUI の `GET /models` で model folder type を取得 |
| `models-folder` | ComfyUI の `GET /models/{folder}` で指定 folder の model list を取得 |
| `models-experimental` | GET /experiment/models の JSON。 |
| `models-experimental-folder` | parameters.model_folder を指定。GET /experiment/models/{folder} の JSON。 |
| `model-preview` | parameters.model_folder、model_path_index（数字の文字列）、model_file（安全な相対 path）を指定。WebP bytes を返す。 |
| `embeddings` | ComfyUI の `GET /embeddings` で embedding 一覧を取得 |
| `extensions` | ComfyUI の `GET /extensions` で web extension 一覧を取得 |
| `features` | ComfyUI の `GET /features` で server capability を取得 |
| `upload-image` | parameters.upload で media の画像キーを指定。body は任意の multipart 設定。overwrite は未指定時 true。 |
| `upload-mask` | parameters.upload で media の mask キーを指定。body.original_ref.filename が必須。 |
| `asset-list` | body に include_tags、exclude_tags、tags_all、tags_any、tags_none の配列、name_contains、limit（1〜500）、offset、after、sort、order を指定。 |
| `asset-get` | `parameters.asset_id` の UUID を使って Optional Asset API の `GET /api/assets/{id}` を呼び、Asset record schema を検証 |
| `asset-content` | 同じ UUID で `GET /api/assets/{id}/content` を呼び、binary response を改行なしで結果の data として返す。`body` の string `disposition` は query に指定する |
| `asset-hash-exists` | parameters.asset_hash に blake3: と64桁の16進数を指定。HEAD の結果を exists boolean に変換。 |
| `asset-tags` | Optional Asset API の `GET /api/tags` に prefix、pagination、order、include-zero query を送り、TagsList / TagUsage response を検証 |
| `asset-tags-refine` | Optional Asset API の `GET /api/assets/tags/refine` に反復 tag filters、name_contains、limit を送り、TagHistogram の tag_counts object を検証 |
| `asset-update` | `parameters.asset_id` と `body` の name / user_metadata / preview_id を使って `PUT /api/assets/{id}` を呼び、Asset response を検証 |
| `asset-delete` | `parameters.asset_id` で `DELETE /api/assets/{id}` を呼び、空の HTTP 204 を検証。record は削除されるが通常の content row / file は残る |
| `asset-tags-add` | `parameters.asset_id` と `tags` 配列で `POST /api/assets/{id}/tags` を呼び、TagsAdd response を検証 |
| `asset-tags-remove` | `parameters.asset_id` と `tags` 配列を JSON body として `DELETE /api/assets/{id}/tags` へ送り、TagsRemove response を検証 |
| `asset-upload` | parameters.upload の media キー、または body の既存 hash を指定。body に tags、name、user_metadata を指定可能。multipart を送る。 |
| `asset-create-from-hash` | `body` の BLAKE3 hash と任意 metadata を JSON で `POST /api/assets/from-hash` へ送り、AssetCreated response と HTTP 201 を検証 |
| `asset-seed` | optional `roots` と `wait` を受け取り、filesystem scan の `POST /api/assets/seed` を呼ぶ。202 started または完了 response の schema を検証 |
| `asset-seed-status` | `GET /api/assets/seed/status` の state、progress、errors schema を検証 |
| `asset-seed-cancel` | `POST /api/assets/seed/cancel` を呼び、`cancelling` / `idle` response を検証 |
| `asset-prune` | `POST /api/assets/prune` を呼び、marked count と `completed` / `cancelled` status を検証。欠落 content の記録を更新し、asset record / file は削除しない |
| `asset-export` | body に job_ids または asset_ids の配列が必要。naming_strategy、job_asset_name_filters、include_previews は任意。task JSON を返す。 |
| `asset-export-status` | `GET /api/tasks/{task_id}` の task identity、status、payload、optional result schema を検証 |
| `asset-export-url` | `GET /api/assets/exports/{exportName}` の `/api/view` URL を検証 |
| `asset-export-download` | `GET /api/view?filename={exportName}&type=temp&subfolder=exports` の ZIP bytes を無加工で結果の data として返す |
| `view` | body.filename が必須。任意の type、subfolder、preview、channel は文字列。画像 bytes を返す。 |
| `view-metadata` | parameters.metadata_folder と body.filename が必須。metadata JSON を返す。 |
| `system-stats` | ComfyUI の `GET /system_stats` から system/device 状態を取得 |
| `default-workflow` | ComfyUI の `GET /default_workflow` から既定 workflow JSON を取得 |
| `prompt-status` | ComfyUI の `GET /prompt` から現在の queue status を取得 |
| `workflow-templates` | ComfyUI の `GET /workflow_templates` から custom node workflow template 一覧を取得 |
| `template-file` | ComfyUI の `/api/workflow_templates/{module}/...` から `parameters.template_path` の template file を取得 |
| `i18n` | ComfyUI の `GET /i18n` から custom node 翻訳を取得 |
| `web-ui` | ComfyUI の `GET /` から frontend HTML を結果の data として返す |
| `users` | ComfyUI の `GET /users` で storage 状態・ユーザー情報を取得。response は multi-user 設定により異なる |
| `user-create` | ComfyUI の `POST /users` で `body` の username を使って user を作成 |
| `settings-get` | parameters.setting_id は任意。未指定なら全 settings JSON。 |
| `settings-set` | parameters.setting_id は任意。body に設定 object、ID 指定時はその値を指定。 |
| `userdata-list` | body.dir が必須。recurse、full_info、split を任意の query として指定。 |
| `userdata-list-v2` | body.path、recurse、full_info、split を任意の query として指定。 |
| `userdata-get` | parameters.userdata_path に安全な相対 path を指定。raw bytes を返す。 |
| `userdata-put` | parameters.userdata_path と parameters.upload の media キーを指定。body に任意の full_info、overwrite。 |
| `userdata-delete` | parameters.userdata_path を指定して削除。 |
| `userdata-move` | parameters.userdata_path、userdata_destination を指定。body に任意の full_info、overwrite。 |
| `jobs` | ComfyUI の `GET /api/jobs` で job 一覧を取得。`body` に status/workflow_id/sort_by/sort_order/limit/offset を指定 |
| `job` | ComfyUI の `GET /api/jobs/{job_id}` で `parameters.prompt_id` の job を取得 |
| `job-cancel` | ComfyUI の `POST /api/jobs/{job_id}/cancel` で `parameters.prompt_id` の job を取消 |
| `jobs-cancel` | ComfyUI の `POST /api/jobs/cancel` で `body` の `job_ids` 配列にある job を取消。配列には UUID を1〜100件指定し、他の field は指定できない。応答は server の結果をそのまま出力する |

## stable-diffusion-api

| action | 入力・動作 |
| --- | --- |
| `progress` | GET /sdapi/v1/progress。body.skip_current_image は任意の boolean。 |
| `routes` | GET /openapi.json。body は指定しない。 |
| `gradio-info` | GET Gradio /info。body.serialize は任意の boolean。parameters.gradio_path_prefix で prefix を指定。 |
| `gradio-queue-status` | GET `/queue/status` の queue size、推定 wait time、任意 metrics を取得し schema を検証する。reverse proxy path prefix に対応 |
| `gradio-startup-events` | GET `/startup-events` を呼び、startup callback を今回実行したかを boolean で返す。未実行の場合は callback を起動する。reverse proxy path prefix に対応 |
| `gradio-reset` | POST Gradio /reset。body に session_hash と非負整数 fn_index を指定。 |
| `pending-tasks` | GET /internal/pending-tasks。body は指定しない。 |
| `internal-progress` | POST /internal/progress。body に JSON object を指定。 |
| `quicksettings-hint` | A1111 の UI 内部 API。download は応答 bytes を 結果の data として返す |
| `ping` | A1111 の UI 内部 API。download は応答 bytes を 結果の data として返す |
| `profile-startup` | A1111 の UI 内部 API。download は応答 bytes を 結果の data として返す |
| `sysinfo` | A1111 の UI 内部 API。download は応答 bytes を 結果の data として返す |
| `sysinfo-download` | A1111 の UI 内部 API。download は応答 bytes を 結果の data として返す |
| `interrogate` | A1111 の `POST /sdapi/v1/interrogate`。`body` に Base64 `image` と `clip` / `deepdanbooru` の `model` を指定 |
| `interrupt` | A1111 の `POST /sdapi/v1/interrupt` で実行中処理を停止 |
| `skip` | A1111 の `POST /sdapi/v1/skip` で現在の処理を skip |
| `extra-single-image` | A1111 の `POST /sdapi/v1/extra-single-image` で画像を処理。`body` に Base64 `image` と任意の upscaler fields を指定 |
| `extra-batch-images` | A1111 の `POST /sdapi/v1/extra-batch-images` で画像一覧を処理。`body` に `{name,data}` 配列の `imageList` と任意の upscaler fields を指定 |
| `png-info` | A1111 の `POST /sdapi/v1/png-info` で PNG 情報を解析。`body` に Base64 `image` を指定 |
| `options` | A1111 の `GET /sdapi/v1/options` で WebUI 設定を取得 |
| `options-set` | A1111 の `POST /sdapi/v1/options` で設定を更新。`body` に非空 JSON object を指定 |
| `create-embedding` | POST /sdapi/v1/create/embedding。body に非空 object を指定。 |
| `create-hypernetwork` | POST /sdapi/v1/create/hypernetwork。body に非空 object を指定。 |
| `train-embedding` | POST /sdapi/v1/train/embedding。body に非空 object を指定。 |
| `train-hypernetwork` | POST /sdapi/v1/train/hypernetwork。body に非空 object を指定。 |
| `cmd-flags` | A1111 の command-line flags JSON を取得 |
| `samplers` | A1111 の sampler/scheduler/upscaler 選択肢を JSON で取得 |
| `schedulers` | A1111 の sampler/scheduler/upscaler 選択肢を JSON で取得 |
| `upscalers` | A1111 の sampler/scheduler/upscaler 選択肢を JSON で取得 |
| `latent-upscale-modes` | A1111 の sampler/scheduler/upscaler 選択肢を JSON で取得 |
| `stable-diffusion-webui-models` | A1111 のモデル・VAE・hypernetwork・restorer・style・embedding 情報を JSON で取得 |
| `stable-diffusion-webui-vae` | A1111 のモデル・VAE・hypernetwork・restorer・style・embedding 情報を JSON で取得 |
| `hypernetworks` | A1111 のモデル・VAE・hypernetwork・restorer・style・embedding 情報を JSON で取得 |
| `face-restorers` | A1111 のモデル・VAE・hypernetwork・restorer・style・embedding 情報を JSON で取得 |
| `realesrgan-models` | A1111 のモデル・VAE・hypernetwork・restorer・style・embedding 情報を JSON で取得 |
| `prompt-styles` | A1111 のモデル・VAE・hypernetwork・restorer・style・embedding 情報を JSON で取得 |
| `embeddings` | A1111 のモデル・VAE・hypernetwork・restorer・style・embedding 情報を JSON で取得 |
| `refresh-embeddings` | A1111 の embedding/checkpoint/VAE 一覧を再読込。body は指定しない |
| `refresh-checkpoints` | A1111 の embedding/checkpoint/VAE 一覧を再読込。body は指定しない |
| `refresh-vae` | A1111 の embedding/checkpoint/VAE 一覧を再読込。body は指定しない |
| `memory` | A1111 の memory、txt2img/img2img script 名、script API metadata、extension metadata を取得 |
| `scripts` | A1111 の memory、txt2img/img2img script 名、script API metadata、extension metadata を取得 |
| `script-info` | A1111 の memory、txt2img/img2img script 名、script API metadata、extension metadata を取得 |
| `extensions` | A1111 の memory、txt2img/img2img script 名、script API metadata、extension metadata を取得 |
| `unload-checkpoint` | A1111 の現在の model weights を unload、または current model を device へ reload。body は指定しない |
| `reload-checkpoint` | A1111 の現在の model weights を unload、または current model を device へ reload。body は指定しない |
| `server-kill` | A1111 の server control API。server 起動時に `--api-server-stop` が必要。body は指定しない |
| `server-restart` | A1111 の server control API。server 起動時に `--api-server-stop` が必要。body は指定しない |
| `server-stop` | A1111 の server control API。server 起動時に `--api-server-stop` が必要。body は指定しない |

Gradio の呼出しは operation=gradio と callback を使用します。汎用 HTTP と WebSocket は request、stream、websocket を使用してください。
