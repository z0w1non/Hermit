# AGENTS.md

## プロジェクト

- `Hermit` は C++20 で実装された CLI アプリケーションです。Windows adapter と Linux/macOS 用 POSIX adapter を実装しています。Linux/macOS の build・runtime matrix は検証中で、確認前に対応済みと記載しません。
- `CMakeLists.txt` がビルド構成と source/test target の正本です。`Hermit/` がアプリ実装、`Hermit/platform/<os>/` が OS adapter、`test/` が Google Test suite です。`Makefile` が開発用 build/test target を提供します。Visual Studio solution は削除済みで、残る Visual Studio project metadata は supported workflow に含めません。
- Boost components `program_options`, `url`, `nowide`, `stacktrace`, `log`, `process`, and `filesystem` are discovered by CMake. Linux/macOS also require libcurl 7.86 or newer for WebSocket support; vcpkg is optional and may be supplied through its CMake toolchain file. The default workflow has no Visual Studio/MSBuild dependency.

## 実装時の方針

- 既存の構成に合わせ、変更範囲を必要な箇所に限定してください。
- 変更完了前に差分全体をレビューし、目的・対象範囲との一致、設計と責務、不要な複雑さ、回帰の可能性、必要な資料同期を確認してください。作業規模とリスクに応じて段階化し、小さな変更に形式的な計画や無関係な検証を課さないでください。
- 検証はユーザー要件と変更リスクに応じて選び、既存のビルド・テスト手順に従ってください。要求された成果物や利用シナリオも必要に応じて確認し、実施した確認と結果、未実施項目と理由を区別して報告してください。実行していない検証を成功扱いしないでください。
- 命名規則は Google C++ Style Guide の Naming を基準にします。型名（class/struct/enum/type alias/concept）は `PascalCase`、関数・メソッド名は `PascalCase`（accessor/mutator は `snake_case` 可）、変数・関数引数・struct のデータメンバーは `snake_case`、class のデータメンバーは末尾 `_` を付けた `snake_case`、名前空間は `snake_case`、列挙子と定数は `kPascalCase`、マクロは `UPPER_SNAKE_CASE` とします。テンプレート引数は型なら型名、値なら変数・定数の規則に従います。未適用の既存コードは、その箇所を修正するときに変更範囲に沿って段階的に適用し、命名変更だけを目的に無関係なコードへ変更を広げません。外部 API・OS・プロトコルが要求する名前、生成コード、既存ライブラリとの相互運用名は、その外部規約を優先する理由を明示して例外にできます。
- 公開 CLI オプションと同じ設定を表す INI key は、名前全体を小文字 kebab-case にし、語の区切りにハイフンだけを使ってください（例: `--request-json` / `request-json = ...`）。名前空間を示すドット、アンダースコア、大文字は使いません。オプション名を変更するときに旧名の互換 alias は用意せず、旧表記を拒否します。位置引数の command/subcommand はオプション名とは別に既存 CLI 文法へ従います。
- 公開 backend ID、provider 固有 option prefix、root command には提供元が識別できる正式名を使い、製品名を推測させるプロジェクト固有の省略を導入しません（例: text-generation-webui、koboldcpp、stable-diffusion-webui、style-bert-vits2、comfyui、lm-studio）。製品名称の一般的な表記も確認し、公開名と内部識別子を分けます。
- CLI option を追加・変更するたびに、task/backend 間の意味共有が正当か、所有 command/backend、default、adapter mapping、help/INI/docs を見直します。`llm` は他 modality や backend API を含む root namespace にせず、意味が保証できる設定だけ共有します。適用外 option は parse/validation で拒否します。
- C++ の書式は `.editorconfig` に従ってください。文字コードは UTF-8、改行は LF、インデントはスペース 4 個です。
- インクルードは安定した依存群から順に記述してください。順序は標準ライブラリ、外部ライブラリ、プロジェクト固有のヘッダー、Windows 系ヘッダーとし、各群の間には空行を 1 行だけ挿入してください。`Windows.h` のようにマクロや識別子で名前空間を汚染するヘッダーは最後に配置してください。
- Windows の Unicode ビルドと C++20 を前提にしてください。プラットフォーム固有の処理を変更する場合は既存の Windows 対応を保ってください。
- `Windows.h` を利用するソースでは、インクルード前に `WIN32_LEAN_AND_MEAN`、`STRICT`、`NOMINMAX` を必要な場合だけ定義し、インクルード後に `IN`、`OUT`、`NEAR`、`FAR` などの汎用マクロを undef して Windows ヘッダーの汚染を局所化してください。Windows API を使わないソースには `Windows.h` や関連する前処理を追加しないでください。
- 外部依存を追加・更新する場合は `vcpkg.json` と関連する設定を確認してください。
- C++ のローカル変数、定数、メンバー初期化では一様初期化 (`{}`) を優先してください。単純な初期化宣言も、型推論・代入が必要な場合を除き、可能な限り `=` ではなく `{}` を使用してください。既存コードを変更する際は変更範囲内でこの規約へ合わせてください。
- nlohmann JSON には以下の専用規則を適用し、直前の一般的な一様初期化の優先規則より優先します。`nlohmann::json`、`nlohmann::ordered_json` とその alias は通常の型命名規則に従い、局所 alias は `Json` など PascalCase にします。既存 JSON value や `parse` など JSON value を返す式から value をコピー／移動初期化するときは `Json value = expression;` を使います（例: `Json copy = source;`、`Json parsed = Json::parse(text);`、`Json moved = std::move(source);`）。`Json value{expression};` は initializer-list constructor により意図しない一要素 array になる可能性があるため使いません。参照は通常の参照束縛規則に従い、`const Json& value{source};` のように書けます。JSON 以外の型からの変換にはこの規則を機械的に適用せず、変換の意図と期待する shape が明確な初期化方法を選びます。
- 新しい JSON container は意図する shape を明示してください。object は `Json::object({{"key", value}})`、array は `Json::array({value})`、空 object / array は `Json::object()` / `Json::array()` を使います。scalar への変換は `Json value = scalar;` のように書きます。`Json{}` と `Json value{}` は null であり、空 container の表記には使いません。initializer-list はその場で object / array を構築するときに限り、既存 JSON value のコピー／移動には使いません。
- JSON のローカル変数・引数・メンバー名は通常の C++ 命名規則に従います。JSON property 名は wire format や外部 API の schema が定める表記を保ち、内部変数名の規則へ機械的に置き換えません。
- JSON の変換や schema を変更・追加した場合は、テストで期待する shape を確認します。必要に応じて object/array の判定だけでなく、必須 key、値の型、配列要素、空入力時の結果まで検証してください。単に既存 JSON 値を受け渡す箇所へ重複した shape 検査を追加する必要はありません。
- `third_party/` は作業対象外です。内容の閲覧・検索・編集・移動・削除を行わず、依頼された作業の対象や検証対象にも含めないでください。
- `vcpkg_installed/` は作業対象外です。内容の閲覧・検索・編集・移動・削除を行わず、依頼された作業の対象や検証対象にも含めないでください。
- `x64/`、`vcpkg_installed/` などの生成物やローカル環境の設定を、依頼なくコミット対象に含めないでください。
- 開発者の個人情報を Git 管理対象に含めないでください。具体的には、ユーザー名、ホームディレクトリの絶対パス、メールアドレス、マシン名、ローカルの SDK／ツール配置、ユーザー固有の設定・認証情報を、ソース、資料、ログ、生成 XML、コミットメッセージへ記録しないでください。
- ビルドログ、診断ダンプなどに個人情報が含まれる場合は、Git 管理外へ置くか、個人情報をプレースホルダーへ置換してから保存してください。新しいローカル生成物は `.gitignore` へ追加し、コミット前に `git diff --check` と個人パス・メールアドレスの検索で確認してください。
- ヘッダー、インクルード、名前空間、設定型などの依存関係を整理・変更した場合は、同じ変更で `docs/SPECIFICATION.md` のファイル構成表とヘッダー依存関係表を更新してください。
- コード分割・依存整理では、特定の統合ヘッダーを減らすことだけを目的にせず、疎結合、高凝集、情報隠蔽、循環依存の回避、変更理由とコンパイル単位が一致する適切な分割粒度を優先してください。分割後は各実装が責務に対応する直接依存だけを参照するようにしてください。
- マクロ機能は汎用スクリプト言語へ拡張せず、公開 placeholder grammar の式限定を維持し、statement AST・parser 段階の実験を製品機能ロードマップと混同しないでください。機能数やコード量の削減を目標にせず、Hermit 実行時コンテキストとの連携価値を維持・強化し、既存の公開機能を保ってリファクタリングしてください。機能の非推奨化・削除は、必要性、利用状況、移行経路、失われる価値を明示した計画を用意し、ユーザーの明示判断を得た場合に限ります。外部 script は既存機能を置き換える前提ではなく、利用者の選択肢を増やす連携先として扱ってください。詳細は [`docs/MACRO_STRATEGY.md`](docs/MACRO_STRATEGY.md) を参照し、無断 telemetry を導入しないでください。
- 依存整理スキルを使用する場合は、単一ファイルの修正で完了扱いにせず、プロジェクト全体を再走査しながら複数の責務単位へ反復適用してください。未整理の対象がなくなるか、利点がなくなる、または解決不能なビルド阻害を記録するまで継続してください。
- 並列ビルドや長時間のバックグラウンド処理を開始した場合は、セッションを保持して定期的に状態・最新出力・終了コードを確認してください。チャットから進行を確認できない状態で処理を放置したり、終了を推測して完了報告したりしないでください。
- Makefile の build/test 並列数は `nproc`、`getconf`、macOS `sysctl`、Windows `NUMBER_OF_PROCESSORS` から検出した論理 CPU 数−1を上限とし、`BUILD_JOBS` の明示値も上限を超えないよう clamp します（論理 CPU 数が1以下なら最低1 job）。検出結果を偽る `LOGICAL_CPUS` の上書きは認めません。
- スキルからビルド・テストを起動する場合は、チャットに紐づく PTY/コンソールセッションへ接続して実行し、コンソール出力で進捗を確認できる状態を維持してください。切断された非表示プロセスとして起動しないでください。
- 開発方針、作業対象範囲、命名規則、ビルド・テスト手順などの方針に変更があった場合は、その変更内容を同じ変更単位で本 `AGENTS.md` 自身にも反映してください。`AGENTS.md` と実際の方針が一致しない状態を残さないでください。

## 宣言的要求と自律的な開発計画

- プロジェクトの宣言的要求の正本は [`docs/REQUIREMENTS.md`](docs/REQUIREMENTS.md) とします。ユーザーは要求を同資料へ直接記載するか、追加・変更・削除する項目と内容を明示して更新を指示します。
- ユーザーが明示的に要求を記載または更新するよう指示していない限り、エージェントは要求本文を新設・改変・削除・再解釈して正本へ反映してはいけません。実装上の観測、課題、改善案、優先順位は要求として追記せず、`docs/ISSUES.md`、仕様書、計画へ記録します。
- 要求の追加・変更を指示された場合は、要求の目的、規範的な要件、受け入れ条件、必要に応じて対象範囲・制約を要求資料へ記録します。曖昧さが作業の正否を左右するときは、その部分を質問し、回答までは依存する実装を確定しません。
- 開発継続・要求実現・課題解決を依頼された場合、作業開始時に要求資料と `docs/ISSUES.md` を読み、現行実装、テスト、ビルド設定、関連資料と照合して自律的に実施計画を作成します。要求を満たす依存順・優先順位・変更対象・検証方法を選び、未解決課題や試行履歴も計画へ反映します。
- 計画は要求への適合を上位目的とし、課題票は既知の作業候補として扱います。要求と課題票・現行実装が食い違う場合は要求を勝手に変更せず、矛盾と影響を記録して、安全に独立して進められる作業を続け、必要な決定だけユーザーへ確認します。
- 要求を実現するための通常の実装判断、作業分割、テスト・資料更新、可逆なローカル変更は自律して行います。要求の意味・受け入れ条件・外部に対する不可逆な操作を変える判断は、明示的なユーザー指示なしに行いません。
- 要求項目の状態や実装状況を管理する場合も、規範的な要求文を変更せず、要求IDを参照した進捗欄または別の計画・課題資料へ記録します。資料更新後は要求と実装・テストの対応を確認します。

## 参照用項目 ID

- 複数資料から参照される要求・課題・段階・知見には、種類が識別できる接頭辞付きの固定 ID を割り当てます。標準形式は `<種類>-<連番>` または `<種類>-<分野>-<連番>` で、連番は3桁以上とします。
- ID は並び順や優先度を表しません。表の順序を変えても ID を変更せず、既存 ID の再採番・再利用をしません。本文中の相互参照には連番だけでなく完全な ID を使います。
- 資料別の接頭辞は、要求 `REQ-NNN`、課題 `ISS-NNN`、マクロ parser 段階 `MPR-STG-NNN` とします。開発知見台帳は分野接頭辞 `QI`、`EVAL`、`DI`、`BUILD` と短い対象名を続ける形式を維持し、台帳内で連番を一意にします。
- 既存 ID を変更する必要が生じた場合は、参照を一括更新し、旧 ID から新 ID への対応を移行記録へ残します。単なる表の並べ替えや名称変更を理由に ID を変更しません。

## 技術資料の更新タイミング

- 公開 CLI オプション、設定値、実行方法、入出力仕様を変更した場合は、同じ変更で `README.md` を更新してください。
- ファイル構成、公開 API、クラス・型・関数の責務、ヘッダー依存関係、ビルド構成を変更した場合は、同じ変更で `docs/SPECIFICATION.md` を更新してください。
- vcpkg の依存関係、復元方法、ビルド前提条件を変更した場合は、`vcpkg.json`・`vcpkg-configuration.json` と `README.md` / `SPECIFICATION.md` の関連記述を同期してください。
- ビルド・テスト手順や検証結果を変更した場合は、該当する手順資料とプロジェクト固有スキル（`.agents/skills/`）を更新してください。
- 課題の追加・状態変更・次アクション・課題単位の検証・解決履歴は `docs/ISSUES.md` を唯一の正本として更新し、他の資料には要約とリンクだけを残してください。次回以降の課題解決では、作業開始時にこの台帳を読み、優先度と依存を計画へ反映してください。解決済み課題を削除せず、解決内容と検証結果を記録してください。
- `docs/SPECIFICATION.md` は現行実装の技術仕様を管理し、課題の表・状態・次アクション・履歴は持たず、課題管理方針と `docs/ISSUES.md` への参照だけを残してください。
- 課題表は優先度の高いものを先に並べ、同一優先度内では依存性注入など前提となる境界から解決順序に従って並べてください。依存性を注入できないため単体テストを実装できない課題は、通常のテスト不足より優先して「高」として記録してください。
- 資料更新後は、対象資料の記述を実装・プロジェクト設定と照合し、古い記述、未記載の公開仕様、実装と矛盾する依存関係を残さないでください。
- 資料の日時、数量単位、課題状態、検証記録は [`docs/DOCUMENTATION_CONVENTIONS.md`](docs/DOCUMENTATION_CONVENTIONS.md) に従い、単位や状態の説明を値そのものへ混在させないでください。外部 API/CLI が定める field 名・単位は保持し、必要な換算は資料上で明示してください。
- 技術資料で見出しを追加・変更した場合は、変更箇所だけでなく文書全体の見出しレベル、章の順序、目次相当の階層構造を再確認し、親子関係が不自然な状態を残さないでください。

## ビルドボトルネック調査の方法

- GCC は `-ftime-report`、Clang は `-ftime-trace` を release flags に設定し、project launcher の専用 build directory で翻訳単位・link・全体時間を計測します。手順は [`build-profile/README.md`](build-profile/README.md) に従います。
- compiler version、generator、build type、並列度、依存復元状態、ホスト負荷を記録し、比較前後で条件を揃えます。Visual Studio の旧計測ログは履歴として保存し、新 toolchain の値と混同しません。
- 計測用 build artifact は ignored `build-profile-output/` に置き、要約・比較結果は `build-profile/` に用途と日付を含む名前で保存します。C++20 設定と通常の link 条件を保ちます。
## ビルドとテスト

- `CMakeLists.txt` がビルド構成の正本です。各作業セッションの開始時に project bootstrap launcher の `toolchain-info` (`./build.ps1 toolchain-info` または `bash ./bootstrap-posix-toolchain.sh toolchain-info`) を実行し、その checkout が選択した Make/CMake/compiler の path と version を確認します。build/test/clean/check、compiler・generator の確認、ビルド診断や profiling など、ビルドツールを起動する作業は毎回 project launcher (`<launcher> <target>`) 経由です。launcher が失敗した場合は終了コードと理由を記録し、host PATH のツールへ切り替えません。Windows launcher は作業ツリー内 `.tools/msys64/` の絶対 path を選び、POSIX launcher は package manager で用意した tool を絶対 path で選びます。個別の診断が launcher に未対応なら、launcher を拡張して同じ取得済み toolchain を渡せるようにしてから実行します。Visual Studio/MSBuild は必要条件にしません。
- Boost は CMake package discovery を使います。vcpkg は任意で、使用時は CMake toolchain file を指定します。復元済み package の `vcpkg_installed/` や `third_party/` の内容を開かず編集しません。
- launcher の共有 CMake build tree は `HERMIT_BUILD_TESTS=ON` で構成するため、Google Test は build bootstrap で用意します。通常の `build` は test executable を作成・実行しません。launcher の `test` は全 module、`test-affected` は指定 module のみを build/run し、`TEST_FILTER` で case を絞れます。変更に対応した範囲の test target を選び、共通機能など影響範囲が限定できないときは全 suite を実行します。loopback runtime tests は `127.0.0.1` のみに接続し、外部ネットワークへ切り替えません。
- Windows HTTPS/process adapter は `Hermit/platform/windows/`、Linux/macOS の libcurl HTTPS/POSIX process adapter は `Hermit/platform/posix/` に置きます。CMake は Linux/macOS を選択しますが build/runtime matrix は未検証なので、確認前に cross-platform 対応済みと記載しません。
- 依存・compiler・build tool のライセンスは [`docs/DEPENDENCIES.md`](docs/DEPENDENCIES.md) で区別します。配布物を作る際は実際にリンク/同梱した runtime library と vendored component の notice を再確認します。
- 長時間のビルド/テストは終了コードを取得できるまで process/session を保持します。阻害要因と確認事実は `docs/ISSUES.md` または専門資料に記録し、未検証の成功を報告しません。
- 恒久的に許可するコマンドは [`docs/APPROVED_COMMANDS.md`](docs/APPROVED_COMMANDS.md) に、実行可能な command prefix、目的、範囲、許可状態を記録します。記載された prefix と範囲の両方に一致する場合だけ恒久許可として扱い、単発許可は恒久許可一覧へ追加しません。追加・変更・取消はユーザーの明示指示に従い、コマンド全体や実行パラメーターの範囲を曖昧に広げません。sandbox、権限、OS、workdir、toolchain 起動が実行を阻む場合、一覧を理由に別経路へ迂回したり、拒否後に自動再試行したりせず、確認済みの影響と代替可能な独立作業を `docs/ISSUES.md` または専門資料へ記録して報告します。実際の platform approval が要求される場合はその仕組みを使い、自動 review 結果を人間の許可とみなしません。指定 writable root と実際の workspace editor の書込範囲が食い違う場合は成功を許可と解釈せず停止します。
- 作業完了時に未解決課題または計画段階が残る場合は、次の具体作業を報告します。
## 対話用の採番

- ユーザーが選択・回答しやすいよう、提示する作業案、ユーザー判断が必要な質問、質問に対する想定回答にそれぞれ ID を付けます。形式は `<接頭辞>-<3桁以上の連番>` とします。
- 作業案は `PLAN-NNN`、質問は `Q-NNN`、質問への想定回答・選択肢は `A-NNN` を使います。想定回答には対応する質問 ID を併記します。
- 連番は同じ assistant 応答内で接頭辞ごとに `001` から順に付け、別の応答ではリセットします。これは会話内の一時的な参照用であり、要求・課題・開発知見など永続 ID として登録・参照してはいけません。
- ユーザーには必要なら ID で回答できることを示し、自由記述も同じく受け付けます。選択肢が必要ない単純な質問や報告には、形式的に選択肢を増やしません。
