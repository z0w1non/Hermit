# ユーザー確認事項

製品仕様や要求の意味を確定するため、ユーザーの判断が必要な事項を管理します。通常の実装選択、検証範囲、既に明示された決定や承認は確認待ちに登録しません。各項目には確認が必要な理由、現状の事実、決定を要する質問、影響範囲、回答後の処置を記録します。

backend に関する確認では、対象 backend の公式 API/guide を公開契約の基準にします。Hermit 固有の挙動が食い違えば上流に合わせ、複数 backend の差が残る場合は情報損失や意図しない副作用を防ぐ安全な共通動作を優先します。この基準だけで一意に決められない場合を確認待ちに残します。

## 判断時に確認する主要観点

各確認事項には、判断に直接関係する観点だけを付けます。観点は見落とし防止と一覧の検索に使う分類であり、新しい仕様要件や追加質問ではありません。関係しない観点まで一律に回答する必要はありません。

| 観点 | 確認する内容 |
| --- | --- |
| 公開動作 | 利用者に見える成功・失敗時の挙動、出力形式、データの保存・上書き、既存操作との互換性。 |
| 適用範囲 | 対象 command、backend、model、option、runtime mode、および指定が無効になる組合せ。 |
| 値・既定 | 省略時と明示時の差、既定値、受理する型・値域・境界、server 側設定への委譲。 |
| 優先規則 | CLI と INI、複数 selector、共存する option、request field の衝突時にどれを採用するか。 |
| 互換性 | upstream の版・fork・拡張・起動条件による差、旧構文や既存利用者への移行影響。 |
| 安全性・副作用 | 認証・分離、破壊的操作、外部接続、OS・ユーザー環境への変更と復元条件。 |
| 検証条件 | loopback と実 server の証拠の違い、再現に必要な model・設定・platform・権限。 |

判断の提示では、現在確認できた事実と未確認事項を分け、回答が必要な選択だけを示します。推奨案がある場合は事実と区別し、選ばなかった場合に変わる契約や価値も明記します。回答後は選択を所管する正本へ反映し、完了した項目を確認待ちから外します。

## 未解決の確認事項

現時点で未解決の製品判断はありません。実装・資料同期中の採択済み判断は下表で追跡します。実装上の作業キューは [`ISSUES.md`](ISSUES.md) を正本とします。

## 採択済み判断

backend の公式 API/guide と Hermit の公開契約を照合し、次の基準を一貫して適用する判断を採択しました。

1. 上流の HTTP/API schema と handler の挙動を公開契約の基準とし、UI の初期値や独自慣習より優先する。
2. 結果を黙って捨てる指定、効果のない option、曖昧な競合は受理せず、可能なら処理開始前に拒否する。
3. API が省略を server 設定継承や標準選択として定義する field は、未指定時に送らない。明示値だけを送信する。
4. 生成データは stdout、診断・logging は stderr、通常ファイル出力は指定先へ分ける。
5. OS の証明書 trust store など外部状態を、test のために変更しない。

| ID | 採択した方針 | 状態 |
| --- | --- | --- |
| UDEC-001 | 現行の二段階 config 解決を維持する。CLI 明示値は同じ INI key より優先し、選択済み strict schema で再解析する。 | 実装・test 現状維持 |
| UDEC-002 | Text Generation Web UI では Mirostat（`--mirostat-mode` が0以外）と Dynamic Temperature（`--text-generation-webui-dynamic-temperature`）の併用を拒否する。 | CLI/INI validation・回帰・guide 同期済み |
| UDEC-003 | llama.cpp の native conversation ID semantics を保つ。ID は共有 server 上の capability として秘匿し、非信頼利用者を共有する場合は server 側認証・分離を必須とする注意を資料へ記載する。client 側で互換性を壊す制限は加えない。 | help・README・仕様・inventory 同期済み |
| UDEC-004 | `--llama-cpp-realtime-sample-rate` は llama.cpp scope に限定する。16 kHz 固定の vLLM には無関係な option を公開しない。 | 実装・CLI/INI regression 済み |
| UDEC-005 | vLLM embeddings の `--embedding-options` による `input` override を許可し、messages-shaped multimodal input を backend schema へ渡す。typed text/token-ID input との同時指定は拒否する。 | 実装・adapter/CLI loopback regression 済み |
| UDEC-006 | backend port は全 platform で10進数1..65535に限定し、service 名・0・範囲外値を CLI/INI で拒否する。 | 実装・CLI/INI regression 済み |
| UDEC-007 | `--comfyui-api-prefix` は実際に route を選ぶ操作だけで受理する。固定 route upload と絶対 path の raw WebSocket では受理しない。 | 実装・CLI/INI regression 済み |
| UDEC-008 | vLLM-Omni の upload API と同じく、同名 uploaded voice は既定で置換する。Hermit の client-side `--replace-voice` guard は廃止し、server 側 `immutable` policy を上書き禁止の手段とする。 | 実装・adapter/CLI loopback regression 済み |
| UDEC-009 | TextGen response count は1に限定する。現在の単一テキスト stdout/output-file 契約で扱えない残りの choices を要求前に拒否する。 | 実装・CLI/INI regression 済み |
| UDEC-010 | Text Generation Web UI の `--text-generation-webui-max-tokens-per-second` は completions streaming の場合だけ受理する。非 streaming と chat-completions では効果がないため拒否する。 | CLI/INI validation・回帰・upstream guide 同期済み |
| UDEC-011 | TextGen truncation length は少なくとも生成上限より大きく、prompt と generation の双方に正の token budget を確保できる値に限定する。auto-max 時も空 prompt budget を許さない。 | 実装・CLI/INI regression 済み |
| UDEC-012 | Text Generation Web UI の `sampler_priority` 既定順序を upstream preset と一致させる。 | 既定値・CLI/INI 回帰・upstream preset 同期済み |
| UDEC-013 | KoboldCpp context は明示値があればそれを使い、省略時は `/api/v1/config/max_context_length` から取得する。取得失敗・不正値時は fallback せず生成前に失敗させる。 | 実装・focused regression 済み |
| UDEC-014 | `generate` の stdout と output file は生成本文だけに保つ。logprobs は KoboldCpp が保持し、既存 `generation logprobs` 操作から別途取得する契約を help/資料に明記する。 | help・README・仕様・回帰同期済み |
| UDEC-015 | AUTOMATIC1111 の sampler selector は upstream の `sampler_name or sampler_index` semantics に合わせる。sampler-index 明示時は既定 name を省略し、name/index の同時明示を拒否する。 | CLI・回帰・仕様同期済み |
| UDEC-016 | AUTOMATIC1111 が上書きする `do_not_save_samples` / `do_not_save_grid` を typed option/request field から除去する。保存動作は有効な `save_images` で制御する。 | option/config/request/test から除去済み |
| UDEC-017 | API model と型が合わない string `comments` option を typed CLI から除去する。server/fork 固有 object は generic generation options の明示 JSON passthrough に委ねる。 | option/config/request/test から除去済み |
| UDEC-018 | Hermit の generate は画像取得・保存を契約とするため `send_images=false` を request 前に拒否する。 | parser・request-builder regression 済み |
| UDEC-019 | `firstpass_image` は標準 txt2img API が string を image へ decode せず処理 object に渡すため、効果が保証されない typed option を公開しない。 | option/config/request から除去済み。CLI regression は拒否を確認 |
| UDEC-021 | Highres scale は upstream default 2.0 とし、有限の正数のみ受理する。 | 実装・parser/request regression 済み |
| UDEC-022 | Highres upscaler は既定で field を省略し、server の選択に委ねる。明示名は送信する。 | 実装・request regression 済み |
| UDEC-023 | 標準 API にない `hr_checkpoint_name` typed option を除去する。 | option/config/request/test から除去済み |
| UDEC-024 | `image_guidance_scale` は未指定時に省略し、明示された有限値だけを送る。UI slider default は API default を上書きしない。 | 実装・parser/request regression 済み |
| UDEC-025 | 標準 API handler が画像 decode しない `latent_mask` typed option を除去する。 | option/config/request/test から除去済み |
| UDEC-026 | 軸別 mask blur の明示値は combined default より優先し、combined field を省略する。scalar を明示しながら軸値も明示した競合は拒否する。 | 実装・parser/request regression 済み |
| UDEC-028 | AUTOMATIC1111 inpainting fill の既定は UI 初期値ではなく API/processing default `0` に合わせる。 | CLI default 回帰・仕様同期済み |
| UDEC-029 | AUTOMATIC1111 inpaint full-resolution の既定は UI 初期値ではなく API/processing default `true` に合わせる。 | CLI default 回帰・仕様同期済み |
| UDEC-030 | AUTOMATIC1111 inpaint full-resolution padding の既定は UI 初期値ではなく API/processing default `0` に合わせる。API field にない UI slider range/step 制約は追加しない。 | CLI default 回帰・仕様同期済み |
| UDEC-031 | `initial_noise_multiplier` は未指定時に省略して server 設定を継承し、明示値だけを送る。 | 実装・parser/request regression 済み |
| UDEC-032 | console logging は stderr に出し、text generation output は logging の有無によらず stdout に維持する。 | 実装・runtime tests 済み |
| UDEC-033 | trust store を変更しない。trusted WSS handshake 成功 test は chain-valid な fixture を得るまで保留し、untrusted certificate rejection の証拠を維持する。WinHTTP に request-local trust anchor 設定は見当たらず、unknown-CA ignore は既定検証を試さない。 | 判断適用済み・Windows は公開 endpoint で成功 |
| UDEC-034 | `generate` の応答区間除去を reasoning 固有機能から汎用化する。`--strip-section-start` と `--strip-section-end` の両方が非空の場合、各開始 marker から直後の終了 marker までを両 marker ごと削除し、未対応の開始 marker とその後は保持する。旧 option 名の alias は設けない。 | CLI/INI・実装・回帰・仕様へ反映済み |
| UDEC-035 | 各 backend 接続の省略 port は、その backend の公式 server/API 既定 port に揃える。専用 operation や Editor/API 経路でも同じ server を指す場合は共通の既定 port を使い、利用者が CLI/INI で明示した port は維持する。 | Style-Bert-VITS2 実装・parser regression・仕様同期済み。test 未実行 |
| UDEC-036 | CLI usage/configuration error は終了状態2、既知の runtime error は1、予期しない例外と内部 logic error は70、成功は0とする。例外の最終表示は分類付きで stderr に一度出し、log sink に例外本文・prompt・生成データ・HTTP body・credential・利用者指定値を含めない。log file 初期化失敗時は警告を stderr に出し stderr logging へ fallback する。 | 実装・回帰・仕様同期済み |

## 判断不要として終了した項目

以下は一時的に確認候補となりましたが、upstream 契約の再確認によりユーザー判断が不要と確定した ID です。未解決の確認事項ではありません。調査経緯は [`ISSUE_HISTORY.md`](ISSUE_HISTORY.md) にあります。

| ID | 終了理由 |
| --- | --- |
| UDEC-020 | AUTOMATIC1111 の現行 API が first-phase width/height を受け付け処理することを確認し、CLI 側の値検証で契約を定めたため、採否のユーザー判断は不要となった。 |
| UDEC-027 | AUTOMATIC1111 の現行 img2img schema と処理が `mask_round` を使用することを確認し、option の有効範囲を upstream 根拠で確定できたため、採否のユーザー判断は不要となった。 |

## 運用

- 新しい確認事項は、要求・製品動作・外部への影響をユーザー判断なしに変えられず、独立して確定できない場合に限って登録します。通常の可逆な実装判断は登録せず作業を進めます。
- 質問前に実装・資料・根拠を確認し、判断対象、現在の動作、影響を回答可能な形にします。質問する際はこの資料の ID を使い、goal が有効な会話では対話用参照 ID を付けません。
- 回答後は状態と決定内容を更新し、対象の正本へ規範や仕様を反映します。解決済み項目は確認待ち表から外し、決定を所管する正本へ記録します。
- 承認済みコマンドは [`APPROVED_COMMANDS.md`](APPROVED_COMMANDS.md) を正本とします。この資料に単発の実行承認を複製しません。
