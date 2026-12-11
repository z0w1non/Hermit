---
name: hermit-build-test
description: Hermit の toolchain bootstrap を使った CMake/Makefile ビルドと影響範囲を絞った Google Test 実行手順。
metadata:
  short-description: Hermit のビルドと単体テスト
---

# Hermit のビルドと単体テスト

build/test の詳細、権限、target 選択は [`docs/TESTING.md`](../../../docs/TESTING.md) を正本として参照します。`CMakeLists.txt` が build 構成の正本です。

## ビルド

- 現在の実行対象は Windows x64/MSYS2/GCC です。POSIX bootstrap と workflow は保持していますが、Linux/macOS の環境準備・build/runtime 検証は無期限保留です。再開指示までは POSIX package manager を実行せず、検証済みとも扱いません。状態は `docs/ISSUES.md` の ISS-040 を参照します。
- build/test/check/clean と compiler を起動する操作は project launcher 経由で実行します。toolchain 選択、失敗時の扱い、`toolchain-info` の条件は [`docs/TESTING.md`](../../../docs/TESTING.md) に従います。
- Windows x64 では `./build.ps1 build` を実行します。固定版の MSYS2 base archive を取得・SHA-256 検証し、作業ツリー内の `.tools/msys64/` に展開後、Make、CMake、MinGW-w64 GCC、Boost、ccache を pacman で導入します。launcher は `pacman -Q` で必要 package が未導入と確認した場合だけ full system update と package installation を行います。bash/pacman の起動・照会エラーは package 不足として扱わず終了します。launcher は project-local tool を絶対 path で選択して Make を起動します。
- Windows launcher の初回権限要求、loopback、MSYS2 起動障害の扱いは [`docs/TESTING.md`](../../../docs/TESTING.md) に従います。
- POSIX bootstrap は Linux の必須 apt package または macOS の必須 Homebrew formula が不足する場合だけ package manager の更新・導入を実行します。各 launcher invocation では package の有無と tool path を確認します。
- Windows の standalone CLI smoke は、実行 process の `PATH` に project-local `.tools/msys64/ucrt64/bin` と `.tools/msys64/usr/bin` を含め、GCC runtime DLL を解決します。`build.ps1` が設定する PATH は launcher の子 process 用で、別起動した CLI へは引き継がれません。runtime DLL は build output へコピーせず、配布時は license review が済むまで同梱しません。
- `./build.ps1 test` は全 module のテストを build/run します。
- 影響範囲を絞る場合は `test-affected` と対象 module/filter を使います。
- 通常作業では launcher を利用します。CLI option inventory と backend API operation 数量の確認も `./build.ps1 check-cli-option-inventory` または `bash ./bootstrap-posix-toolchain.sh check-cli-option-inventory` を使います。
- `ExceptionSafeMain` の HTTP command dispatch scope / handler を変更した場合は、`./build.ps1 check-runtime-dispatch` または `bash ./bootstrap-posix-toolchain.sh check-runtime-dispatch` を実行し、delegated handler TU を含めて handler が dispatch gate から漏れていないことを確認します。
- Linux/macOS の bootstrap、adapter、外部依存の前提は [`docs/TESTING.md`](../../../docs/TESTING.md) と [`docs/DEPENDENCIES.md`](../../../docs/DEPENDENCIES.md) を参照します。
- `HERMIT_BUILD_TESTS` は CMake の既定値で `OFF` ですが、Makefile launcher はアプリとテストを共有する build tree を構成するため `ON` にしています。通常の `build` は test executable を実行・生成しません。
- 並列度の上限と `BUILD_JOBS` の扱いは Makefile と [`docs/TESTING.md`](../../../docs/TESTING.md) を参照します。
- 高速な反復buildでは launcher の `build` target を再利用します。Makefile は Release を `-O1 -DNDEBUG -pipe` で構成し、ccache があれば compiler launcher として使います。既存 cache に generator/build type/test 設定が一致すれば再configureせず、CMake の依存判定で変更された翻訳単位だけを再buildします。toolchain 設定を変えた場合も launcher 経由で再構成します。
- MSYS2/GCC/Make は build-only です。runtime dependency の配布条件は [`docs/DEPENDENCIES.md`](../../../docs/DEPENDENCIES.md) に従います。
- Linux/macOS adapter と workflow は source に保持しますが、compiler/build/runtime matrix はユーザー指示により無期限保留です。明示的な再開指示があるまでは非 Windows toolchain を導入・実行しません。再開後の libcurl TLS backend と runtime license review は `docs/DEPENDENCIES.md` に従います。
- 依存ライセンスと配布時の注意は `docs/DEPENDENCIES.md` を確認します。未監査の vendored component を再配布済みと扱いません。

## 単体テスト

- launcher の `test` は全 module を、`test-affected` は指定 module を build/run します。target/filter の記法は [`docs/TESTING.md`](../../../docs/TESTING.md) を参照します。
- `TEST_FILTER="<suite>.<case>"` を追加すると、選択 module 内の Google Test cases をさらに絞れます。
- module 名は `test_<module>.cpp` から `hermit_test_<module>` として作られます。影響範囲を限定できない場合は全 test targets を選びます。
- core tests は `hermit_test_core`（shared foundation contracts。実装テストは `test/core/foundation_*.cpp` に責務別配置）、`hermit_test_core_cli`（CLI/INI）、`hermit_test_core_runtime`（backend dispatch/runtime）の3 target に分けています。変更領域に対応する target を選び、横断変更では複数 target を指定します。
- 変更範囲に応じて検証対象を選びます。session の保持、loopback、初回権限要求は [`docs/TESTING.md`](../../../docs/TESTING.md) に従います。
- launcher が検証を開始できない場合は、終了コードと理由を記録します。実行できなかった検証を成功扱いしません。

## 結果の報告

利用した generator、compiler、依存の復元有無、ビルド終了コードを報告します。実際に使っていない toolchain での成功や、未対応 platform の動作を推測しません。
