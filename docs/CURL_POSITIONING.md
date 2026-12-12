# curl との差別化・拡張戦略

## 目的

curl との機能重複だけを理由に Hermit の機能を追加・維持することも、curl があることだけを理由に除外することもしません。backend 統合への寄与、利用価値、保守負荷、移行影響を見て、転送機能・AI backend 対応・生成 workflow の構成を調整します。Hermit の価値は AI API の意味を理解した操作と、それらを生成 workflow へ結び付けることに置きます。

## 製品境界

curl は URL を介したデータ転送ツールで、HTTP 以外を含む広範なプロトコル、転送制御、複数転送を扱う。[公式の機能一覧](https://curl.se/docs/features.html) と[マニュアル](https://curl.se/docs/manpage.html)がその範囲を示している。この成熟した基盤と競合すること自体を避けるのではなく、Hermit でも利用者価値につながる転送・互換性機能を改善する。Hermit の優位は AI API の意味を理解した操作と、それらを生成 workflow へ直接つなぐことに置く。

Hermit は、複数の AI backend に対する汎用 HTTP request/stream と API 固有の task command の両方を提供します。task 層には prompt 展開、反復、テキスト・画像・音声生成、ComfyUI workflow、生成物保存があります。汎用 transport と task 機能は、実際の利用価値と保守負荷を照合して維持・改善・統合・縮小します。

| 利用者の作業 | 主に使う道具 | 理由 |
| --- | --- | --- |
| 汎用 URL 転送と豊富なプロトコル運用 | curl、または用途を満たす場合は Hermit | curl は成熟した選択肢。用途と既存 workflow に合う道具を選ぶ。 |
| AI backend の API、モデル・タスク固有の request/response | Hermit と curl のどちらも選択可能 | curl は raw transport、Hermit は task command、設定共有、response contract、backend 固有の操作を提供する。 |
| prompt から複数 backend/modality の生成、反復、成果物保存 | Hermit | API 呼び出しを越えた生成 task を直接実行し、出力を次段へ渡せる。 |
| raw route のデバッグ、短い一回限りの転送 | curl または Hermit `backend-api request\|stream` | 同じ route を使える相互運用性を保つ。用途と既存 workflow で道具を選ぶ。 |

## 差別化の柱

1. **転送・互換性の価値を評価する:** raw request, streaming, WebSocket, binary input/output, timeout/auth 等は AI server の利用価値と保守コストを見て追加・改善・統合・縮小する。
2. **AI task を直接表す command:** `generate`, `models`, `embeddings`, `rerank`, `pooling`, `classify`, `comfyui` などで method/path の手組みを減らし、request/response contract と出力を検証する。
3. **workflow の実行能力:** prompt file、式マクロ、反復番号、出力先、複数 backend/modality をつなぎ、手作業で複製せず生成工程を動かす。
4. **backend の広さと深さ:** REQ-005 に従い、対象9 backend の公開 API を網羅し、モデル/機能条件と互換差を明示する。

これらは現行機能に基づく製品方針であり、性能優位、利用者数、他製品にない機能を実証済みと主張するものではない。

## 実行方針

### 1. 現在の製品境界

- `backend-api request|stream` は typed command がない route に使えます。WebSocket、binary I/O、認証、timeout など個別の transport capability は、backend 統合の実用性と保守コストを見て評価します。
- 専用 task command は request/response contract や backend 固有の意味を扱います。API operation と regression 対応の現在値は [`BACKEND_WEB_API_COVERAGE.md`](BACKEND_WEB_API_COVERAGE.md)、要求全体の残件は [`DEVELOPMENT_PLAN.md`](DEVELOPMENT_PLAN.md) と [`ISSUES.md`](ISSUES.md) を参照します。
- 以前の追加作業と検証結果は [`ISSUE_HISTORY.md`](ISSUE_HISTORY.md) にあります。この戦略資料には実装順や古い test 数を複製しません。

### 2. 今後の評価: 三層を個別に判断する

- **Transfer:** curl と重複することだけで汎用機能を対象外にしません。AI backend 接続で不足と価値が確認された認証、timeout、streaming、binary、protocol control は追加・統合し、保守負荷に見合わなければ縮小・削除します。
- **Backend:** operation 台帳と、保留対象外 operation の専用回帰 test への対応付けは完了しています。ユーザー指示で保留中の vLLM Responses API 3件は未完了のまま維持し、再開指示を待ちます。版・起動条件・model・extension による live availability/互換性は実サーバー環境が使える場合に確認します。最新状態は [`ISS-030`](ISSUES.md) と coverage 台帳を参照します。
- **Workflow:** 入力から backend 実行、候補の評価・選別、成果物保存・次段への受け渡しまでを評価し、利用価値に応じて追加・統合・縮小を選びます。
- 各変更は実利用手順への影響、専用 contract tests、所管する仕様資料・対応台帳を照合します。新規追加だけでなく、低価値な機能の統合・縮小・削除も移行影響とともに評価します。README は導入手順・代表例・利用機能の入口に影響する場合に更新します。

### 3. 継続: API 幅と task 価値を分けて管理する

- REQ-005 の API 網羅性は [`BACKEND_WEB_API_COVERAGE.md`](BACKEND_WEB_API_COVERAGE.md) と [`ISS-030`](ISSUES.md) で追跡します。既知の operation を再調査せず、新しい upstream/runtime 根拠に応じて更新します。
- curl との互換性・併用可能性を維持しながら、Hermit を選ぶと減る backend-specific 手作業と workflow 手順を測る。
- 機能の追加・変更・削除では transfer、backend semantics、workflow のどの価値と保守負荷に影響するかを示します。公開機能は一律維持を前提にしません。

## 進捗の判定

- **幅:** 対象 backend API と transport operation の対応・検証範囲が要件に対して十分か、残る未確認条件を含めて説明できる。
- **深さ:** AI task の request/response、model condition、workflow 連携が専用 command と test に表現されている。
- **実証:** 改善ごとに利用手順、Hermit が省く手作業、専用 tests、成果物の振る舞いを追跡できる。
- **棲み分け:** curl の利用を妨げず、Hermit 独自の転送、AI task、workflow 能力が保守負荷に見合う価値を提供している。

この戦略は要求本文を追加せず、現在の製品方針と実施順を記録する。新しい規範的な製品要求が必要になった場合は、ユーザーの指示を得て `docs/REQUIREMENTS.md` に登録する。
