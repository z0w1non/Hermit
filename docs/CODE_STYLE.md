# C++ コード規約

この文書は C++ ソースの命名、初期化、include、Windows API、JSON に関する実装規約を定義します。CLI と INI の公開名・option 適用範囲は [`CLI_DESIGN.md`](CLI_DESIGN.md)、責務分割と依存整理の作業手順は [dependency organization skill](../.agents/skills/hermit-dependency-organization/SKILL.md) を参照してください。

## 基本規則

- C++20 と `.editorconfig` に従い、UTF-8、LF、スペース4個のインデントを使います。
- 命名は Google C++ Style Guide を基準とします。型 (`class` / `struct` / `enum` / alias / concept) は `PascalCase`、関数・メソッドは `PascalCase`（accessor/mutator は `snake_case` 可）、変数・引数・struct data member は `snake_case`、class data member は末尾 `_` 付きの `snake_case`、namespace は `snake_case`、enum value・定数は `kPascalCase`、macro は `UPPER_SNAKE_CASE` とします。template parameter は型なら型名、値なら変数・定数の規則に従います。
- 既存コードへ命名規則を適用するときは、依頼範囲内で段階的に行います。命名変更だけのために無関係な変更を広げません。外部 API、OS、protocol、生成コード、library interoperability が固有名を要求する場合は、理由を示して外部規約を優先できます。
- include は standard library、external library、project header、Windows header の順とし、各 group 間に空行を1行入れます。汚染性のある Windows header は最後に置きます。
- 一様初期化 (`{}`) を優先し、単純な初期化宣言も可能なら `{}` を使います。代入、copy assignment、lambda capture、default argument 等、宣言時初期化が適さない用途では `=` を使えます。narrowing を防ぐ一様初期化の利点を保ち、暗黙変換が必要な場合は意図を明示します。
- 既存コードを変更するときも規約違反を増やさず、変更範囲に含まれる単純な初期化宣言はこの規則へ揃えます。

## Windows API

- Windows は Unicode build を前提にします。platform-specific 処理を変更するときは既存 Windows 対応を保ちます。
- Windows API を使う source のみが Windows SDK header を include します。`Windows.h` を使う場合、必要な `WIN32_LEAN_AND_MEAN`、`STRICT`、`NOMINMAX` を include 前に定義し、include 後に `IN`、`OUT`、`NEAR`、`FAR` などの汎用 macro を undef して汚染を局所化します。

## nlohmann JSON

nlohmann JSON の初期化には、一般的な一様初期化規則より次の専用規則を優先します。

- `nlohmann::json` / `nlohmann::ordered_json` と alias は通常の型命名規則に従い、局所 alias は `Json` など `PascalCase` にします。
- 既存 JSON value や `parse` など JSON value を返す式から copy/move initialize するときは `Json value = expression;` を使います。`Json value{expression};` は initializer-list constructor で意図しない一要素 array になる可能性があるため使いません。
- 参照は通常の参照束縛に従い、`const Json& value{source};` と書けます。JSON 以外からの変換には copy initialization 規則を機械的に適用せず、意図する shape に合う形式を選びます。
- 新しい container は shape を明示します。object は `Json::object({{"key", value}})`、array は `Json::array({value})`、空 container は `Json::object()` / `Json::array()`、scalar conversion は `Json value = scalar;` を使います。`Json{}` と `Json value{}` は null であり、空 container ではありません。
- initializer-list は object/array をその場で構築するときに限り使い、既存 JSON value の copy/move には使いません。JSON property 名は wire format / external schema の表記を保ちます。
- JSON の変換や schema を追加・変更した場合は、対象に応じて expected shape、必須 key、value type、array element、empty input の結果を test します。既存 JSON value を受け渡すだけの箇所に重複した shape 検査は加えません。
