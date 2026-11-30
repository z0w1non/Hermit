#ifndef HERMIT_LLM_TYPES_HPP
#define HERMIT_LLM_TYPES_HPP

#include <string>
#include <string_view>

#include <boost/describe.hpp>

#include "nlohmann/json.hpp"

namespace hermit
{
    struct LlmBackendParameters
    {
        virtual ~LlmBackendParameters() {}
        virtual nlohmann::json GetRequestForCompletions(std::string_view prompt, int max_tokens) const = 0;
        virtual std::string ParseResponseForCompletions(const std::string& response) const = 0;
        virtual nlohmann::json GetRequestForTokenCount(std::string_view prompt) const = 0;
        virtual int ParseResponseForTokenCount(const std::string& response) const = 0;
        virtual nlohmann::json GetRequestForChatCompletions(const nlohmann::json& messages) const = 0;
        virtual std::string ParseResponseForChatCompletions(const std::string& response) const = 0;
        virtual int GetMaxTokens() const = 0;
        virtual int GetTruncationLength() const = 0;
    };
    BOOST_DEFINE_ENUM_CLASS(LlmMode, kCompletions, kChatCompletions);
}

#endif
