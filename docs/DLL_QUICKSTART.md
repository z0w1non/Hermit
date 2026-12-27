# C++ DLL クイックスタート

## 配布物

Windows x64/MSYS2/GCC の Release を使用します。repository root で `.\build.ps1 build-library` を実行し、CMake install で header、DLL、CMake package を配置します。DLL と依存 runtime は同じアーキテクチャを使用してください。依存の一覧は [DEPENDENCIES.md](DEPENDENCIES.md) を参照してください。

```powershell
cmake --install build-network --config Release --prefix ./hermit-install
```

## consumer の構成

```cmake
find_package(Hermit CONFIG REQUIRED)
add_executable(my_app main.cpp)
target_link_libraries(my_app PRIVATE hermit::cpp)
```

configure 時に `CMAKE_PREFIX_PATH` に install prefix を指定します。Boost filesystem の package も検出できる必要があります。実行時に DLL と依存 runtime をロードできる場所に配置し、DLL の path を引数で渡します。

```cpp
#include <hermit/library.hpp>
#include <iostream>

int main(int argc, char** argv)
{
    if (argc != 2 && argc != 3) return 2;
    try
    {
        hermit::Library library{ argv[1] };
        hermit::LibraryRequest request;
        request.backend = "ollama";
        request.operation = "models";
        if (argc == 3) request.port = argv[2];
        auto result = library.Execute(request);
        if (result.status != HERMIT_OK)
        {
            std::cerr << "Hermit status " << result.status << ", HTTP " << result.http_status << '\n';
            return 1;
        }
        std::cout << result.data;
    }
    catch (const std::exception&)
    {
        std::cerr << "Unable to load or execute Hermit.\n";
        return 1;
    }
}
```

DLL path の後に port を指定できます。省略時は Ollama の既定接続先を使用します。host は request.host で指定します。接続失敗時は [操作ガイド](DLL_OPERATION_GUIDE.md) を参照してください。streaming と WebSocket の例は [library/examples](../library/examples) にあります。stream の例は DLL path に続けて任意の引数を渡すと最初の chunk で取消します。

consumer の build 後、DLL の絶対 path を渡して実行します。モデル名は利用可能なモデルに合わせてください。認証が必要な場合は `request.api_key` にキーを設定します。キーをソースやログに保存しないでください。

## 次に読む資料

- [API リファレンス](DLL_API_REFERENCE.md) は型、関数、所有権を説明します。
- [操作リファレンス](DLL_OPERATION_REFERENCE.md) は backend と操作の対応を示します。
- [互換性と移行](DLL_COMPATIBILITY.md) は DLL 更新時の確認手順を示します。
