---
name: hermit-build-test
description: Hermit の変更範囲に合わせて build、Google Test、整合 gate を選び、project launcher で検証する手順。
metadata:
  short-description: Hermit のビルドと単体テスト
---

# Hermit のビルドと単体テスト

## 実行手順

1. 変更箇所と影響範囲を特定し、[`docs/TESTING.md`](../../../docs/TESTING.md) の「Current validation scope」と source-to-test mapping から対象 module と必要な gate を選びます。資料だけの変更は Markdown・差分と該当する台帳・生成物を検査します。影響を絞れないコード変更は全 test target を使います。
2. 現在の検証対象は Windows x64/MSYS2/GCC です。非 Windows の環境準備と実測は [`ISS-040`](../../../docs/ISSUES.md) の再開指示まで行いません。
3. Make/CMake/CTest/compiler を起動する場合は project launcher を使います。Windows の初回権限要求、loopback、standalone CLI smoke の実行条件は `docs/TESTING.md` に従います。
4. 検証対象に応じて `.\build.ps1 build`、`.\build.ps1 test-affected -TestTargets <module> [-TestFilter <pattern>]`、`.\build.ps1 test`、`.\build.ps1 check-cli-option-inventory`、`.\build.ps1 check-runtime-dispatch` を選びます。target の用途、filter、toolchain bootstrap、runtime PATH、失敗時の扱いは `TESTING.md` を参照します。
5. chat に紐づく console/PTY session で実行し、終了状態と最終出力を確認します。実行しなかった検証を成功扱いせず、未実施・失敗・成功を分けて報告します。

関連 test と gate の候補は `scripts/plan-validation.ps1 -Phase Edit` で取得できます。実際の変更と照合し、完了時は `-Phase Final` の候補も確認します。大量の出力には launcher の `-Compact` を利用できます。記録の一致は参考情報として扱い、必要な検証を省略しません。詳細は `docs/TESTING.md` を参照します。

Windows 配布物の変更では `scripts/report-executable-footprint.ps1 -RequireDistribution` と `scripts/test-windows-distribution.ps1` を使います。履歴保存と比較の条件は `docs/TESTING.md` に従います。

SDK・配布の変更では `scripts/check-windows-sdk-exports.ps1` と `scripts/test-windows-distribution.ps1` を確認します。診断の集約には `scripts/summarize-validation.ps1` を使用できます。

速度評価には docs/TESTING.md の measure-validation-speed.ps1 と test timing snapshot を使用できます。通常の検証手順と既定設定は維持します。

## 報告

使用した launcher target、選択した test module/filter、build/test の終了状態、未実施項目と blocker を報告します。generator/compiler や依存復元の有無は結果の解釈に影響した場合に記載します。詳細な復旧手順と toolchain 条件は `docs/TESTING.md` を正本とし、本 skill へ複製しません。
