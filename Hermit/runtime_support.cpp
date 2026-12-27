#include <algorithm>
#include <string>
#include <string_view>

#include <boost/algorithm/string.hpp>

#include "builtin.hpp"
#include "runtime.hpp"
#include "value.hpp"
namespace hermit
{
    void SetStaticBuiltinVariables(Config& cfg)
    {
        if (!cfg.macros_enabled) return;
        cfg.ctx.set("stdin", builtin::Stdin(cfg));
    }

    void SetDynamicBuiltinVariables(Config& cfg)
    {
        cfg.ctx.set("date", builtin::Date());
        cfg.ctx.set("time", builtin::Time());
        cfg.ctx.set("datetime", builtin::DateTime());
    }

    std::string SanitizeAsFilename(std::string_view name)
    {
        std::string sanitized{ name.begin(), name.end() };
        std::size_t written{};
        for (const char character : sanitized)
        {
            if (std::string_view{ R"(\/:*?"<>|#{})" }.find(character) != std::string_view::npos) continue;
            sanitized[written++] = character == ' ' ? '_' : character;
        }
        sanitized.resize(written);
        boost::algorithm::trim(sanitized);
        if (sanitized == "." || sanitized == "..")
        {
            sanitized.clear();
        }
        return sanitized;
    }

    std::string_view LanguageIdentifierToExtension(std::string_view language_identifier)
    {
        using Map = StringViewUnorderedMap<std::string_view>;
        static const Map map
        {
            { "assembly", ".asm" },
            { "bash", ".sh" },
            { "bat", ".bat" },
            { "batch", ".bat" },
            { "c", ".c" },
            { "clojure", ".clj" },
            { "cmake", "CMakeLists.txt" },
            { "cmd", ".cmd" },
            { "cpp", ".cpp" },
            { "csharp", ".cs" },
            { "css", ".css" },
            { "csv", ".csv" },
            { "dart", ".dart" },
            { "diff", ".diff" },
            { "dockerfile", "Dockerfile" },
            { "elixir", ".ex" },
            { "erlang", ".erl" },
            { "fish", ".fish" },
            { "fortran", ".f90" },
            { "fsharp", ".fs" },
            { "go", ".go" },
            { "graphql", ".graphql" },
            { "haskell", ".hs" },
            { "html", ".html" },
            { "ini", ".ini" },
            { "java", ".java" },
            { "javascript", ".js" },
            { "json", ".json" },
            { "jsonc", ".jsonc" },
            { "jsx", ".jsx" },
            { "kotlin", ".kt" },
            { "latex", ".tex" },
            { "less", ".less" },
            { "lua", ".lua" },
            { "makefile", "Makefile" },
            { "markdown", ".md" },
            { "perl", ".pl" },
            { "php", ".php" },
            { "powershell", ".ps1" },
            { "python", ".py" },
            { "r", ".r" },
            { "ruby", ".rb" },
            { "rust", ".rs" },
            { "sass", ".sass" },
            { "scala", ".scala" },
            { "scss", ".scss" },
            { "sh", ".sh" },
            { "sql", ".sql" },
            { "swift", ".swift" },
            { "tex", ".tex" },
            { "toml", ".toml" },
            { "tsv", ".tsv" },
            { "tsx", ".tsx" },
            { "typescript", ".ts" },
            { "vbs", ".vbs" },
            { "xml", ".xml" },
            { "yaml", ".yaml" },
            { "zsh", ".zsh" },
            { "plaintext", ".txt" }
        };
        if (const Map::const_iterator iter{ map.find(language_identifier) }; iter != map.end())
        {
            return iter->second;
        }
        return std::string_view{};
    }

}
