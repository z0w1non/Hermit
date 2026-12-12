#include "builtin.hpp"
#include "errors.hpp"
#include "llm_api.hpp"
#include "config.hpp"
#include "string_utils.hpp"
#include "templates.hpp"

namespace hermit::builtin
{
    namespace
    {
        void ValidateTextBackend(const Config& cfg)
        {
            if (cfg.llm.backend == nullptr)
            {
                hermit::ThrowException(MacroException{} << error_info::Description{ "LLM request macros require an active text LLM backend" });
            }
        }

        Value SummaryImpl(MacroArgument args, const public_api::HttpExecutor* executor)
        {
            builtin::ValidateArgumentsSize(args.arguments, 3, 3);
            const std::string_view prompt{ GetOrThrow<std::string>(args.arguments[0]) };
            const std::string& target{ GetOrThrow<std::string>(args.arguments[1]) };
            const int max_tokens{ GetOrThrow<int>(args.arguments[2]) };
            ValidateTextBackend(args.cfg);

            Context pushed{ args.ctx.MakePushed() };
            pushed.set("target", target);
            pushed.set("max_tokens", max_tokens);
            std::string output{ executor
                ? llm::Completions(args.cfg, prompt, pushed, *executor)
                : llm::Completions(args.cfg, prompt, pushed) };
            output = llm::RemoveDelimitedSections(output, args.cfg.llm.strip_section_start, args.cfg.llm.strip_section_end);
            const TokenCountString truncated{ string_utils::TruncateByTokens(output, max_tokens, args.cfg, false) };
            return truncated.str;
        }
    }

    Value Generated(MacroArgument args)
    {
        builtin::ValidateArgumentsSize(args.arguments, 1, 1);
        const std::string_view prompt{ GetOrThrow<std::string>(args.arguments[0]) };
        ValidateTextBackend(args.cfg);

        Context pushed{ args.ctx.MakePushed() };
        return llm::Completions(args.cfg, prompt, pushed);
    }

    Value Generated(MacroArgument args, const public_api::HttpExecutor& executor)
    {
        builtin::ValidateArgumentsSize(args.arguments, 1, 1);
        const std::string_view prompt{ GetOrThrow<std::string>(args.arguments[0]) };
        ValidateTextBackend(args.cfg);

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
