#include "builtin.hpp"
#include "llm_api.hpp"
#include "config.hpp"
#include "string_utils.hpp"
#include "templates.hpp"

namespace hermit::builtin
{
    namespace
    {
        Value SummaryImpl(MacroArgument args, const public_api::HttpExecutor* executor)
        {
            builtin::ValidateArgumentsSize(args.arguments, 3, 3);
            const std::string_view prompt{ GetOrThrow<std::string>(args.arguments[0]) };
            const std::string& target{ GetOrThrow<std::string>(args.arguments[1]) };
            const int max_tokens{ GetOrThrow<int>(args.arguments[2]) };

            Context pushed{ args.ctx.MakePushed() };
            pushed.set("target", target);
            pushed.set("max_tokens", max_tokens);
            std::string output{ executor
                ? llm::Completions(args.cfg, prompt, pushed, *executor)
                : llm::Completions(args.cfg, prompt, pushed) };
            output = llm::RemoveReasoning(output, args.cfg.llm.reasoning_prefix, args.cfg.llm.reasoning_suffix);
            const TokenCountString truncated{ string_utils::TruncateByTokens(output, max_tokens, args.cfg, false) };
            return truncated.str;
        }
    }

    Value CodeBlock(MacroArgument args)
    {
        builtin::ValidateArgumentsSize(args.arguments, 2, 2);
        const std::string_view markdown{ GetOrThrow<std::string>(args.arguments[0]) };
        const std::string_view block_name{ GetOrThrow<std::string>(args.arguments[1]) };
        const llm::CodeBlocks map{ llm::ExtractCodeBlockFromMarkdown(markdown) };
        if (const llm::CodeBlocks::const_iterator iter{ map.find(block_name) }; iter != map.end())
        {
            return iter->second;
        }
        return std::string{};
    }

    Value Generated(MacroArgument args)
    {
        builtin::ValidateArgumentsSize(args.arguments, 1);
        const std::string_view prompt{ GetOrThrow<std::string>(args.arguments[0]) };

        Context pushed{ args.ctx.MakePushed() };
        return llm::Completions(args.cfg, prompt, pushed);
    }

    Value Generated(MacroArgument args, const public_api::HttpExecutor& executor)
    {
        builtin::ValidateArgumentsSize(args.arguments, 1);
        const std::string_view prompt{ GetOrThrow<std::string>(args.arguments[0]) };

        Context pushed{ args.ctx.MakePushed() };
        return llm::Completions(args.cfg, prompt, pushed, executor);
    }

    Value Summary(MacroArgument args)
    {
        return SummaryImpl(args, nullptr);
    }

    Value Summary(MacroArgument args, const public_api::HttpExecutor& executor)
    {
        return SummaryImpl(args, &executor);
    }
}
