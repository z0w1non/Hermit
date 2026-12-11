# 恒久許可コマンド

この資料は、プロジェクト作業で恒久的に許可する command prefix と実行範囲を管理します。許可対象は prefix 文字列と目的・範囲の組み合わせです。ここにない command、別 target、任意引数の追加を暗黙に許可しません。

Codex、OS、sandbox の実行制御はこの一覧で解除されません。別途 platform approval が要求された場合は、その承認機構に従います。承認 review の自動判定を人間の許可とみなしません。

Windows launcher の権限要求、loopback test/smoke の初回実行手順、拒否時の扱いは [`TESTING.md`](TESTING.md) を正本とします。この一覧は command prefix と用途・対象範囲だけを管理し、platform controls を解除しません。

Windows の各 launcher は、platform が提供する昇格実行経路を最初から選び、MSYS2 起動と workspace 内生成物書き込みを実行できる状態で開始します。選択した test/smoke が loopback を使う場合は、`127.0.0.1` bind/connect も同じ初回 invocation に適用します。権限付き再実行を前提にした permission-limited invocation は行いません。

単発許可はこの一覧へ登録しません。恒久許可の追加・変更・取消は、ユーザーが該当する command prefix と用途・範囲を明示した場合に行います。阻害や単発承認の履歴は保存しません。作業中の課題に関する検証阻害は、必要な事実と影響だけを `ISSUES.md` または専門資料へ記録します。

## 現在の恒久許可

| Command prefix | 用途 | 範囲・制約 |
| --- | --- | --- |
| `.\build.ps1 toolchain-info` | Windows project launcher が選択した Make/CMake/compiler の path と version の表示 | launcher が `bootstrap-toolchain.ps1` を呼ぶため、初回または欠落時には project-local MSYS2 package の取得・更新と package record の書き込みを含む。 |
| `.\build.ps1 build` | Windows x64 Release application の build | project-local MSYS2 toolchain を使い、CMake build directory を更新する。launcher の bootstrap が必要な toolchain package を取得・更新する場合がある。 |
| `.\build.ps1 test` | 全 Google Test module の build/run | project-local MSYS2 toolchain と既定 build directory を使う。最初の invocation から MSYS2/bootstrap と生成物書き込みに必要な権限を要求し、対象に loopback test が含まれる場合は `127.0.0.1` bind/connect 権限も同時に要求する。 |
| `.\build.ps1 test-affected -TestTargets <hermit_test_module> [-TestFilter <pattern>]` | 指定 module/case の build/run | `-TestTargets` は `hermit_test_<module>` のみ。最初の invocation から project-local MSYS2 toolchain/bootstrap と生成物書き込みに必要な権限を要求し、選択対象が loopback を使う場合は `127.0.0.1` bind/connect 権限も同時に要求する。 |
| `.\build.ps1 check-cli-option-inventory` | source と CLI option inventory、backend API operation 数量、DEVELOPMENT_PLAN 集計の整合確認 | project-local MSYS2 toolchain を使う。build/check の生成物は既定 build directory 内に限る。 |
| `.\build.ps1 clean` | CMake build artifacts の削除 | `-BuildDirectory` を指定する場合は repository 内の build directory のみ。launcher は repository 外の path を拒否する。 |
| `.\bootstrap-toolchain.ps1` | Windows 用 project-local MSYS2 toolchain の bootstrap/update | 署名検証付き MSYS2 package manager を使い、`.tools/downloads/`、`.tools/msys64/` と `build-toolchain/packages.txt` だけを管理する。system-wide package manager や POSIX toolchain の操作は含まない。 |
| `git diff --check` | 差分の whitespace error 確認 | 読み取り専用。修正や index 更新は含まない。 |

## 許可変更

ユーザーが恒久許可する command prefix を指定したときは、用途・実行範囲・制約を確認できる形で上表へ記録します。許可範囲の変更は既存行の更新として扱い、曖昧な executable、wildcard、任意の引数を許可しません。
