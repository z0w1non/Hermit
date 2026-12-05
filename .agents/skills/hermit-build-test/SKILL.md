---
name: hermit-build-test
description: Hermit の toolchain bootstrap を使った CMake/Makefile ビルドと影響範囲を絞った Google Test 実行手順。
metadata:
  short-description: Hermit のビルドと単体テスト
---

# Hermit のビルドと単体テスト

`CMakeLists.txt` をビルド構成の正本として使います。Visual Studio/MSBuild は不要です。

## ビルド

- 各作業セッションの最初に `./build.ps1 toolchain-info` または `bash ./bootstrap-posix-toolchain.sh toolchain-info` を実行し、その checkout が選んだ Make/CMake/compiler と版を確認します。以降の build/test/check/clean、compiler・generator 確認、profiling、診断も毎回 launcher (`<launcher> <target>`) 経由で実行します。launcher が失敗した場合はその終了コードと理由を記録し、host PATH のツールへ切り替えて作業を続けません。必要な診断が未対応なら project launcher に target/parameter を追加して同じ toolchain の絶対 path と環境を渡します。
- Windows x64 では `./build.ps1 build` を実行します。固定版の MSYS2 base archive を取得・SHA-256 検証し、作業ツリー内の `.tools/msys64/` に展開後、Make、CMake、MinGW-w64 GCC、Boost、ccache を pacman で導入します。launcher はこれらの project-local tool を絶対 path で選択して Make を起動します。
- Google Test/Google Mock は共有 CMake build tree の構成に必要なため、build bootstrap で取得します。`./build.ps1 test` は全 module のテストを build/run します。
- 影響範囲を絞る場合は `./build.ps1 test-affected -TestTargets hermit_test_core -TestFilter 'ParseCommandLine.*'` を使います。`-TestTargets` は複数指定できます。
- 通常作業では launcher を利用します。CLI option inventory の確認も `./build.ps1 check-cli-option-inventory` または `bash ./bootstrap-posix-toolchain.sh check-cli-option-inventory` を使います。
- Linux/macOS では bootstrap が apt/Homebrew の package manager で依存を準備し、Make/CMake/compiler の絶対 path を使います。CTest も bootstrap が PATH の先頭に置く同じ CMake installation から起動します。これらの tool はプロジェクト内へ展開されず、OS の package manager が管理します。CMake は POSIX process と libcurl HTTPS/WebSocket adapter を選びます。libcurl 7.86 以降の development package が必要です。vcpkg を使う場合は manifest の platform 条件に従います。
- `HERMIT_BUILD_TESTS` は CMake の既定値で `OFF` ですが、Makefile launcher はアプリとテストを共有する build tree を構成するため `ON` にしています。通常の `build` は test executable を実行・生成しません。
- Makefile の build/test 並列度は検出した論理 CPU 数から1を引いた値を上限とし、最低1です。`BUILD_JOBS` の指定値も同じ上限へ clamp されます。並列度の制限も含め、Makefile target は必ず launcher 経由で実行します。
- 高速な反復buildでは launcher の `build` target を再利用します。Makefile は Release を `-O1 -DNDEBUG -pipe` で構成し、ccache があれば compiler launcher として使います。既存 cache に generator/build type/test 設定が一致すれば再configureせず、CMake の依存判定で変更された翻訳単位だけを再buildします。toolchain 設定を変えた場合も launcher 経由で再構成します。
- MSYS2パッケージは署名検証され、導入時の版を `build-toolchain/packages.txt` に記録します。MSYS2/GCC/Make は build-only で、bootstrap はコンパイラ runtime DLL をアプリ出力へコピーしません。実行時ライブラリを配布する場合は個別のライセンス確認が必要です。
- Linux/macOS adapter は実装されていますが、その compiler/build/runtime matrix は未検証です。platform build と loopback HTTPS/process contract を確認するまでは supported matrix の完了を主張しません。libcurl TLS backend と配布する runtime の license は `docs/DEPENDENCIES.md` に従って個別確認します。
- 依存ライセンスと配布時の注意は `docs/DEPENDENCIES.md` を確認します。未監査の vendored component を再配布済みと扱いません。

## 単体テスト

- launcher の `test` は全 module を build し全 test target を実行します。
- launcher の `test-affected` は指定 module の executable だけを build/run します。複数 target は空白区切りで指定できます。production と tests は既定で同じ build tree を共有し、`hermit_core` を再利用します。
- `TEST_FILTER="<suite>.<case>"` を追加すると、選択 module 内の Google Test cases をさらに絞れます。
- module 名は `test_<module>.cpp` から `hermit_test_<module>` として作られます。common-source change などで影響範囲を限定できない場合は launcher の `test` を選びます。
- 変更範囲に応じて `test-affected` または `test` を選びます。長時間処理は終了コードを取得するまで session を保持します。loopback runtime tests は `127.0.0.1` のみを使い、外部ネットワークへ切り替えません。

## 結果の報告

利用した generator、compiler、依存の復元有無、ビルド終了コードを報告します。実際に使っていない toolchain での成功や、未対応 platform の動作を推測しません。
