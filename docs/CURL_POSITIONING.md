# curl との差別化・拡張戦略

## 目的

curl が確立した転送機能を不必要に捨てたり、Hermit の対象を狭めたりせず、転送能力・AI backend 対応・生成 workflow の三層を育てる。Hermit が curl と併用されても、単体で使われても、利用者が AI 作業を完了できる価値を広げる。

## 製品境界

curl は URL を介したデータ転送ツールで、HTTP 以外を含む広範なプロトコル、転送制御、複数転送を扱う。[公式の機能一覧](https://curl.se/docs/features.html) と[マニュアル](https://curl.se/docs/manpage.html)がその範囲を示している。この成熟した基盤と競合すること自体を避けるのではなく、Hermit でも利用者価値につながる転送・互換性機能を改善する。Hermit の優位は AI API の意味を理解した操作と、それらを生成 workflow へ直接つなぐことに置く。

Hermit は、複数の AI backend に対する汎用 HTTP request/stream と API 固有の task command の両方を提供する。task 層には prompt 展開、反復と phase、テキスト・画像・音声生成、ComfyUI workflow、生成物保存があり、専用操作がある route と raw request のどちらでも backend を利用できる。汎用 transport は縮小せず、task-specific request/response 契約や workflow を重ねる基盤として育てる。

| 利用者の作業 | 主に使う道具 | 理由 |
| --- | --- | --- |
| 汎用 URL 転送と豊富なプロトコル運用 | curl、または用途を満たす場合は Hermit | curl が成熟した選択肢。利用者の API/workflow と結び付く機能は Hermit 側にも実装し、選択肢を狭めない。 |
| AI backend の API、モデル・タスク固有の request/response | Hermit と curl のどちらも選択可能 | curl は raw transport、Hermit は task command、設定共有、response contract、backend 固有の操作を提供する。 |
| prompt から複数 backend/modality の生成、反復、成果物保存 | Hermit | API 呼び出しを越えた生成 task を直接実行し、出力を次段へ渡せる。 |
| raw route のデバッグ、短い一回限りの転送 | curl または Hermit `backend-api request|stream` | 同じ route を使える相互運用性を保つ。用途と既存 workflow で道具を選ぶ。 |

## 差別化の柱

1. **使える転送・互換性の幅を伸ばす:** raw request, streaming, WebSocket, binary input/output, timeout/auth 等を AI server の運用に必要な形で広げ、route の直接利用も妨げない。
2. **AI task を直接表す command:** `generate`, `models`, `embeddings`, `rerank`, `pooling`, `classify`, `comfyui` などで method/path の手組みを減らし、request/response contract と出力を検証する。
3. **workflow の実行能力:** prompt file、式マクロ、phase、反復番号、出力先、複数 backend/modality をつなぎ、手作業で複製せず生成工程を動かす。
4. **backend の広さと深さ:** REQ-005 に従い、対象9 backend の公開 API を網羅し、モデル/機能条件と互換差を明示する。

これらは現行機能に基づく製品方針であり、性能優位、利用者数、他製品にない機能を実証済みと主張するものではない。

## 実行方針

### 1. 現在: 強みを利用可能にする

- README に task-level workflow を示し、専用 command と汎用 forwarding の両方を利用できることを明確にする。
- vLLM rerank を専用 command、契約検証、回帰 test に結び付けました。これは意味的検索・再順位付けを生成系 CLI から利用できる AI task の追加です。Release x64 solution Build と全342 tests が成功しました。
- vLLM pooling と classification を専用 command として追加し、token-wise の任意 nested result と label/probability classification を扱います。API 契約と CLI の regression tests を追加し、Release x64 build と全347 tests の成功を確認しました。
- vLLM score の `/score`・`/v1/score` と Cohere-compatible `/v2/embed` を専用 command にし、text・image・mixed input と複数 embedding type の契約を検証しました。Release x64 solution Build（警告0・エラー0）と全353 tests が成功しました。
- 汎用 WebSocket に JSON text frame の複数送信、指定件数の text/binary frame 受信を加え、vLLM Realtime の `session.update` / audio append / commit を送れるようにしました。注入 contract test と localhost loopback frame 往復 test を追加し、Release x64 Build と全356 tests が成功しました。
- vLLM audio transcription/translation JSON responses の `text` と任意 verbose segment/usage schema を検証し、diarized transcription SSE の delta/segment/done event を chunk boundary をまたいで確認するようにしました。response stream の file reader を注入可能にし、Release x64 Build と全358 tests が成功しました。
- vLLM rerank の `/rerank`、`/v1/rerank`、`/v2/rerank` を同じ型付き task command で選べるようにし、3 alias の request/response と CLI route 選択を検証します。公式 vLLM 資料では3経路が Jina/Cohere の rerank interface と互換とされています。
- vLLM の CausalLM 用 `/generative_scoring` を `generative-score create` として公開し、label token に対する item ごとの確率評価を型付き request/response contract で扱えるようにしました。tokenizer 依存の token ID とモデル依存の利用条件も README に明記します。
- vLLM の `render create` / `derender create` を追加し、OpenAI request の tokenization・multimodal preprocessing と、token response からの OpenAI-compatible reconstruction を専用 route contract で扱います。render の未知 payload fields は保持し、derender は token-mode と prompt context の要件を検証します。
- `backend-api request|stream` を実用的な汎用機能として維持し、専用 command がない route の用途を引き続き受け持つ。

### 2. 次: 三層を並行して広げる

- **Transfer:** curl で可能な汎用運用を一律に対象外にしない。AI backend 接続で不足が確認された認証、timeout、streaming、binary、protocol control は追加し、同じ transport contract で検証する。
- **Backend:** REQ-005/ISS-030 の全 route inventory を進め、意味のあるモデル task を専用操作へ昇格する。汎用 WebSocket frame transport、vLLM Realtime の基本的な送受信、音声 HTTP の typed JSON/known SSE contract、generative scoring、render/derender task は実装済み。次は `VLLM-014` として vLLM admin/auth route 群と feature-gated operation の棚卸し・専用化を続ける。
- **Workflow:** 入力から backend 実行、候補の評価・選別、成果物保存・次段への受け渡しまでの実作業を評価し、手作業が残る箇所を実装する。
- 各変更は実利用手順、専用 contract tests、README/仕様資料、対応台帳で検証し、性能・網羅性・task 完了度を縮小せず増やす。

### 3. 継続: API 幅と task 価値を分けて管理する

- REQ-005 の API 網羅性を実用性と競争力の正当な軸として扱い、[`BACKEND_WEB_API_COVERAGE.md`](BACKEND_WEB_API_COVERAGE.md) と [`ISS-030`](ISSUES.md) に従って進める。
- curl との互換性・併用可能性を維持しながら、Hermit を選ぶと減る backend-specific 手作業と workflow 手順を測る。
- 新しい機能は transfer, backend semantics, workflow のどの層に価値を加えるかを示し、未対応能力を狭めず追加する。

## 進捗の判定

- **幅:** 対象 backend API と transport operation の対応・検証範囲が拡大している。
- **深さ:** AI task の request/response、model condition、workflow 連携が専用 command と test に表現されている。
- **実証:** 改善ごとに利用手順、Hermit が省く手作業、専用 tests、成果物の振る舞いを追跡できる。
- **棲み分け:** curl の利用を妨げず、Hermit 自身の転送、AI task、workflow 能力の総和が伸びている。

この戦略は要求本文を追加せず、現在の製品方針と実施順を記録する。新しい規範的な製品要求が必要になった場合は、ユーザーの指示を得て `docs/REQUIREMENTS.md` に登録する。
