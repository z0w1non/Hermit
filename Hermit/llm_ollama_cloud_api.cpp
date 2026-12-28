#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

#include <boost/url.hpp>
#include "nlohmann/json.hpp"

#include "config.hpp"
#include "errors.hpp"
#include "generation_json_internal.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "http.hpp"
#include "public_http_api.hpp"
#include "path_segment_internal.hpp"
#include "uuid_internal.hpp"

namespace hermit::llm
{
    namespace
    {
        [[noreturn]] void ThrowInvalidOllamaCloudResponse(std::string_view description)
        {
            hermit::ThrowBackendResponse("Ollama cloud " + std::string{ description });
        }

        [[noreturn]] void ThrowInvalidOllamaAccountResponse(std::string_view description)
        {
            hermit::ThrowBackendResponse("Ollama account " + std::string{ description });
        }

        bool IsNonNegativeNumber(const nlohmann::json& value)
        {
            return value.is_number() && value.get<double>() >= 0.0;
        }

        bool IsNonNegativeInteger(const nlohmann::json& value)
        {
            return value.is_number_unsigned() || (value.is_number_integer() && value.get<std::int64_t>() >= 0);
        }

        bool HasNonEmptyString(const nlohmann::json& object, std::string_view key)
        {
            return object.contains(key) && object.at(key).is_string() && !object.at(key).get_ref<const std::string&>().empty();
        }

        bool IsUtcTimestamp(const nlohmann::json& object, std::string_view key)
        {
            if (!HasNonEmptyString(object, key)) return false;
            const auto& value{ object.at(key).get_ref<const std::string&>() };
            if (value.size() < 20 || value[4] != '-' || value[7] != '-' || value[10] != 'T'
                || value[13] != ':' || value[16] != ':' || value.back() != 'Z') return false;
            const auto digits = [&value](std::size_t start, std::size_t count)
            {
                int result{};
                for (std::size_t i = start; i < start + count; ++i)
                {
                    if (value[i] < '0' || value[i] > '9') return -1;
                    result = result * 10 + value[i] - '0';
                }
                return result;
            };
            if (value.size() != 20 && (value.size() < 22 || value[19] != '.'
                || !std::all_of(value.begin() + 20, value.end() - 1, [](char c) { return c >= '0' && c <= '9'; }))) return false;
            const int year{ digits(0, 4) }, month{ digits(5, 2) }, day{ digits(8, 2) };
            const int hour{ digits(11, 2) }, minute{ digits(14, 2) }, second{ digits(17, 2) };
            return year >= 0 && month >= 1 && day >= 1 && hour >= 0 && hour < 24
                && minute >= 0 && minute < 60 && second >= 0 && second < 60
                && std::chrono::year_month_day{ std::chrono::year{year}, std::chrono::month{static_cast<unsigned>(month)},
                    std::chrono::day{static_cast<unsigned>(day)} }.ok();
        }

        int CompareUtcTimestamps(std::string_view left, std::string_view right)
        {
            const int seconds{ left.substr(0, 19).compare(right.substr(0, 19)) };
            if (seconds != 0) return seconds;
            const auto fraction = [](std::string_view value)
            {
                return value.size() == 20 ? std::string_view{} : value.substr(20, value.size() - 21);
            };
            const auto a{ fraction(left) }, b{ fraction(right) };
            for (std::size_t i{}; i < std::max(a.size(), b.size()); ++i)
            {
                const char x{ i < a.size() ? a[i] : '0' }, y{ i < b.size() ? b[i] : '0' };
                if (x != y) return x < y ? -1 : 1;
            }
            return 0;
        }

        bool ValidateUsageMetrics(const nlohmann::json& metrics)
        {
            if (!metrics.is_object() || !metrics.contains("request_count")
                || !IsNonNegativeInteger(metrics.at("request_count"))) return false;
            if (metrics.contains("usage_usd") && !IsNonNegativeNumber(metrics.at("usage_usd"))) return false;
            for (const std::string_view key : { "input_tokens", "cached_input_tokens", "output_tokens" })
            {
                if (metrics.contains(key) && !IsNonNegativeInteger(metrics.at(key))) return false;
            }
            return true;
        }

        bool ValidateUsageGroups(const nlohmann::json& groups)
        {
            return groups.is_array() && std::all_of(groups.begin(), groups.end(), [](const nlohmann::json& group)
            {
                return group.is_object() && HasNonEmptyString(group, "model") && ValidateUsageMetrics(group);
            });
        }

        bool ValidateUsageBucket(const nlohmann::json& bucket, bool grouped)
        {
            if (!bucket.is_object() || !IsUtcTimestamp(bucket, "from") || !IsUtcTimestamp(bucket, "until")
                || !ValidateUsageMetrics(bucket)) return false;
            if (bucket.contains("partial") && !bucket.at("partial").is_boolean()) return false;
            if (grouped && (!bucket.contains("groups") || !ValidateUsageGroups(bucket.at("groups")))) return false;
            if (bucket.contains("groups") && !ValidateUsageGroups(bucket.at("groups"))) return false;
            return true;
        }

        bool ValidateOllamaUsageResponse(const nlohmann::json& response, const Config& cfg)
        {
            const std::string expected_granularity{ cfg.ollama.usage_range == "24h" ? "hour" : "day" };
            const bool grouped{ cfg.ollama.usage_group_by == "model" };
            if (!response.is_object() || !response.contains("range") || response.at("range") != cfg.ollama.usage_range
                || !response.contains("scope") || response.at("scope") != cfg.ollama.usage_scope
                || !response.contains("granularity") || response.at("granularity") != expected_granularity
                || !IsUtcTimestamp(response, "from") || !IsUtcTimestamp(response, "until")
                || !response.contains("totals") || !ValidateUsageMetrics(response.at("totals"))
                || !response.contains("buckets") || !response.at("buckets").is_array()) return false;
            const auto& from{ response.at("from").get_ref<const std::string&>() };
            const auto& until{ response.at("until").get_ref<const std::string&>() };
            if (CompareUtcTimestamps(from, until) >= 0) return false;
            std::string previous{ from };
            for (const auto& bucket : response.at("buckets"))
            {
                if (!ValidateUsageBucket(bucket, grouped)) return false;
                const auto& start{ bucket.at("from").get_ref<const std::string&>() };
                const auto& end{ bucket.at("until").get_ref<const std::string&>() };
                if (CompareUtcTimestamps(previous, start) > 0 || CompareUtcTimestamps(start, end) >= 0
                    || CompareUtcTimestamps(end, until) > 0) return false;
                previous = end;
            }
            if (grouped && (!response.contains("group_by") || response.at("group_by") != "model"
                || !response.at("totals").contains("groups")
                || !ValidateUsageGroups(response.at("totals").at("groups")))) return false;
            if (grouped && response.at("totals").contains("remainder")
                && !ValidateUsageMetrics(response.at("totals").at("remainder"))) return false;
            if (grouped && response.at("totals").contains("groups") == false) return false;
            if (response.contains("group_by") && response.at("group_by") != "model") return false;
            if (grouped)
            {
                std::unordered_map<std::string, std::size_t> rank;
                const auto& groups{ response.at("totals").at("groups") };
                for (std::size_t index{}; index < groups.size(); ++index)
                {
                    if (!rank.emplace(groups.at(index).at("model").get<std::string>(), index).second) return false;
                }
                for (const auto& bucket : response.at("buckets"))
                {
                    if (!ValidateUsageBucket(bucket, true)) return false;
                    std::size_t next{};
                    for (const auto& group : bucket.at("groups"))
                    {
                        const auto found{ rank.find(group.at("model").get<std::string>()) };
                        if (found == rank.end() || found->second < next) return false;
                        next = found->second + 1;
                    }
                }
                return true;
            }
            return std::all_of(response.at("buckets").begin(), response.at("buckets").end(), [grouped](const nlohmann::json& bucket)
            {
                return ValidateUsageBucket(bucket, grouped);
            });
        }

        bool ValidateLegacyBalanceLimit(const nlohmann::json& included, std::string_view key)
        {
            if (!included.contains(key)) return true;
            const nlohmann::json& limit{ included.at(key) };
            return limit.is_object() && limit.contains("remaining_percent")
                && limit.at("remaining_percent").is_number() && limit.at("remaining_percent").get<double>() >= 0.0
                && limit.at("remaining_percent").get<double>() <= 100.0 && IsUtcTimestamp(limit, "resets_at");
        }

        bool ValidateOllamaBalanceResponse(const nlohmann::json& response)
        {
            if (!response.is_object() || !response.contains("included") || !response.at("included").is_object()
                || !response.contains("purchased") || !response.at("purchased").is_object()) return false;
            const nlohmann::json& included{ response.at("included") };
            const nlohmann::json& purchased{ response.at("purchased") };
            if (!purchased.contains("balance_usd") || !IsNonNegativeNumber(purchased.at("balance_usd"))) return false;
            if (included.contains("balance_usd") && !IsNonNegativeNumber(included.at("balance_usd"))) return false;
            if (included.contains("allowance_usd") && !IsNonNegativeNumber(included.at("allowance_usd"))) return false;
            if (included.contains("period"))
            {
                const nlohmann::json& period{ included.at("period") };
                if (!period.is_object() || !IsUtcTimestamp(period, "from") || !IsUtcTimestamp(period, "until")
                    || CompareUtcTimestamps(period.at("from").get_ref<const std::string&>(),
                        period.at("until").get_ref<const std::string&>()) >= 0) return false;
            }
            if (!ValidateLegacyBalanceLimit(included, "session") || !ValidateLegacyBalanceLimit(included, "weekly")) return false;
            const bool current_plan{ included.contains("balance_usd") && included.contains("allowance_usd")
                && included.contains("period") };
            const bool legacy_plan{ included.contains("session") || included.contains("weekly") };
            return current_plan || legacy_plan;
        }

        bool ValidateOllamaWebSearchResponse(const nlohmann::json& response)
        {
            if (!response.is_object() || !response.contains("results")) return false;
            if (response.at("results").is_null()) return true;
            return response.at("results").is_array()
                && std::all_of(response.at("results").begin(), response.at("results").end(), [](const nlohmann::json& result)
                {
                    return result.is_object()
                        && (!result.contains("title") || result.at("title").is_string())
                        && (!result.contains("url") || result.at("url").is_string())
                        && (!result.contains("content") || result.at("content").is_string());
                });
        }

        bool ValidateOllamaWebFetchResponse(const nlohmann::json& response)
        {
            if (!response.is_object() || !response.contains("title") || !response.at("title").is_string()
                || !response.contains("content") || !response.at("content").is_string()
                || !response.contains("links")) return false;
            if (response.at("links").is_null()) return true;
            return response.at("links").is_array()
                && std::all_of(response.at("links").begin(), response.at("links").end(), [](const nlohmann::json& link)
                {
                    return link.is_string();
                });
        }

        bool IsUuidString(const nlohmann::json& value)
        {
            return value.is_string() && hermit::internal::IsCanonicalUuid(value.get_ref<const std::string&>());
        }

        bool ValidateOllamaAccountResponse(const nlohmann::json& response)
        {
            if (!response.is_object() || !response.contains("id") || !IsUuidString(response.at("id"))) return false;
            for (const std::string_view key : { "email", "name" })
            {
                if (!response.contains(key) || !response.at(key).is_string()) return false;
            }
            for (const std::string_view key : { "bio", "avatarurl", "firstname", "lastname", "plan" })
            {
                if (response.contains(key) && !response.at(key).is_string()) return false;
            }
            return true;
        }

        public_api::HttpRequestData MakeOllamaLocalAccountRequest(const Config& cfg, std::string_view target)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, target, {}, std::move(options)) };
            request.method = public_api::HttpMethod::kPost;
            return request;
        }

        std::string ExecuteOllamaAccountRequest(const Config& cfg, const public_api::HttpExecutor& executor,
            std::string_view target, bool validate_user)
        {
            public_api::HttpRequestData request{ MakeOllamaLocalAccountRequest(cfg, target) };
            if (validate_user) request.accepted_status_codes = { 401 };
            const public_api::HttpResponseData response{ executor(request) };
            if (validate_user && response.status_code == 401)
            {
                const nlohmann::json response_json = internal::ParseGenerationJson(response.body);
                if (!response_json.is_object() || !response_json.contains("error")
                    || response_json.at("error") != "unauthorized" || !HasNonEmptyString(response_json, "signin_url")
                    || !response_json.at("signin_url").get_ref<const std::string&>().starts_with("https://ollama.com/connect?"))
                    ThrowInvalidOllamaAccountResponse("sign-in response does not match the documented schema");
                return response.body;
            }
            public_api::EnsureSuccess(response);
            if (validate_user)
            {
                const nlohmann::json response_json = internal::ParseGenerationJson(response.body);
                if (!ValidateOllamaAccountResponse(response_json))
                    ThrowInvalidOllamaAccountResponse("profile response does not match the documented schema");
            }
            else if (!response.body.empty() && !internal::ParseGenerationJson(response.body).is_null())
            {
                ThrowInvalidOllamaAccountResponse("signout response must be JSON null or empty");
            }
            return response.body;
        }

        public_api::HttpRequestData MakeOllamaCloudGetRequest(const Config& cfg, std::string_view target)
        {
            const bool local_proxy{ (cfg.llm.api_path == "/api/usage" || cfg.llm.api_path == "/api/balance")
                && cfg.llm.backend_name == "ollama" };
            if (local_proxy && !cfg.backend_connection.api_key.empty())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama local cloud proxy uses the server account and does not accept an API key" });
            if (!local_proxy && cfg.backend_connection.api_key.empty())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama cloud usage and balance require --api-key" });
            if (!local_proxy && !cfg.backend_connection.host.starts_with("https://"))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama cloud usage and balance require an https:// host" });

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!local_proxy) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, target, {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            return request;
        }

        std::string ExecuteOllamaCloudGet(const Config& cfg, const public_api::HttpExecutor& executor,
            const public_api::HttpRequestData& request, std::string_view operation)
        {
            if (cfg.llm.api_path == "/api/usage" || cfg.llm.api_path == "/api/balance")
                for (const auto& [name, value] : request.headers)
                {
                    static_cast<void>(value);
                    std::string lower{ name };
                    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c)
                        { return static_cast<char>(std::tolower(c)); });
                    if (lower == "authorization")
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Ollama local cloud proxy does not accept an Authorization header" });
                }
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = internal::ParseGenerationJson(response.body);
            const bool valid{ operation == "usage" ? ValidateOllamaUsageResponse(response_json, cfg)
                : ValidateOllamaBalanceResponse(response_json) };
            if (!valid) ThrowInvalidOllamaCloudResponse(std::string{ operation } + " response does not match the documented schema");
            return response.body;
        }

        std::string ExecuteOllamaWebPost(const Config& cfg, const public_api::HttpExecutor& executor,
            std::string_view path, const nlohmann::json& body, bool (*validate)(const nlohmann::json&),
            std::string_view operation)
        {
            if (cfg.ollama.web_target != "local" && cfg.ollama.web_target != "hosted")
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama web target must be local or hosted" });
            const bool use_local_server{ cfg.ollama.web_target == "local" };
            if (use_local_server && cfg.llm.backend_name != "ollama")
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama local web APIs require the ollama backend" });
            if (use_local_server && !cfg.backend_connection.api_key.empty())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama local web APIs do not accept an API key" });
            if (!use_local_server && (cfg.backend_connection.api_key.empty() || !cfg.backend_connection.host.starts_with("https://")))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama hosted web APIs require --api-key and an https:// host" });
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!use_local_server) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            const std::string_view request_path{ use_local_server
                ? operation == "web search" ? "/api/experimental/web_search" : "/api/experimental/web_fetch"
                : path };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, request_path, body.dump(), std::move(options)) };
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = internal::ParseGenerationJson(response.body);
            if (!validate(response_json)) ThrowInvalidOllamaCloudResponse(
                std::string{ operation } + " response does not match the documented schema");
            return response.body;
        }
    }

    std::string GetOllamaUsage(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        if (cfg.ollama.usage_range != "24h" && cfg.ollama.usage_range != "7d"
            && cfg.ollama.usage_range != "30d")
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "--ollama-usage-range must be 24h, 7d, or 30d" });
        if (cfg.ollama.usage_scope != "self" && cfg.ollama.usage_scope != "team")
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "--ollama-usage-scope must be self or team" });
        if (!cfg.ollama.usage_group_by.empty() && cfg.ollama.usage_group_by != "model")
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "--ollama-usage-group-by only supports model" });

        boost::urls::url target{ "/api/usage" };
        target.params().set("range", cfg.ollama.usage_range);
        target.params().set("scope", cfg.ollama.usage_scope);
        if (!cfg.ollama.usage_group_by.empty()) target.params().set("group_by", cfg.ollama.usage_group_by);
        public_api::HttpRequestData request{ MakeOllamaCloudGetRequest(cfg, target.encoded_target()) };
        internal::AddApiHeaders(cfg, request);
        return ExecuteOllamaCloudGet(cfg, executor, request, "usage");
    }

    std::string GetOllamaBalance(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        public_api::HttpRequestData request{ MakeOllamaCloudGetRequest(cfg, "/api/balance") };
        internal::AddApiHeaders(cfg, request);
        return ExecuteOllamaCloudGet(cfg, executor, request, "balance");
    }

    std::string GetOllamaAccount(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        return ExecuteOllamaAccountRequest(cfg, executor, "/api/me", true);
    }

    std::string SignoutOllamaAccount(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        return ExecuteOllamaAccountRequest(cfg, executor, "/api/signout", false);
    }

    std::string DisconnectOllamaAccount(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        if (!hermit::internal::IsSafeIdentifierSegment(cfg.ollama.account_encoded_key))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "Ollama account disconnect requires a non-empty, non-dot key without control characters" });

        boost::urls::url target{ "/api/user/keys" };
        target.segments().push_back(cfg.ollama.account_encoded_key);
        public_api::HttpRequestData request{ MakeOllamaLocalAccountRequest(cfg, target.encoded_path()) };
        request.method = public_api::HttpMethod::kDelete;
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        return response.body;
    }

    std::string SearchOllamaWeb(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        if (cfg.llm.web_query.empty() || cfg.ollama.web_max_results < 1 || cfg.ollama.web_max_results > 10)
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "Ollama web search requires a query and --ollama-web-max-results from 1 to 10" });
        nlohmann::json body{ { "query", cfg.llm.web_query }, { "max_results", cfg.ollama.web_max_results } };
        return ExecuteOllamaWebPost(cfg, executor, "/api/web_search", body, ValidateOllamaWebSearchResponse, "web search");
    }

    std::string FetchOllamaWeb(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        if (cfg.ollama.web_url.empty())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "Ollama web fetch requires --ollama-web-url" });
        if (!hermit::IsAbsoluteHttpUrl(cfg.ollama.web_url))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "Ollama web fetch URL must be an absolute HTTP or HTTPS URL" });
        nlohmann::json body{ { "url", cfg.ollama.web_url } };
        return ExecuteOllamaWebPost(cfg, executor, "/api/web_fetch", body, ValidateOllamaWebFetchResponse, "web fetch");
    }
}
