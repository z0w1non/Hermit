#include <cmath>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "backend_operation_contract.hpp"
#include "public_types.hpp"
#include "result_index_internal.hpp"

namespace
{
    // A prospective backend, kept outside the production catalog and CLI.
    struct PrototypeEmbeddingAdapter
    {
        hermit::llm::internal::EmbeddingContract contract{
            "example-backend", "/v1/embeddings", "input",
            hermit::llm::internal::Capability::kSupported, true, {} };

        nlohmann::json BuildRequest(const std::string& model, const std::vector<std::string>& inputs) const
        {
            if (model.empty() || inputs.empty()) throw std::invalid_argument{ "Model and inputs are required" };
            return { { "model", model }, { contract.input_field, inputs } };
        }

        bool AcceptResults(const nlohmann::json& results, std::size_t count) const
        {
            if (!results.is_array() || results.size() != count
                || !hermit::llm::internal::HasValidResultIndexes(results, count)) return false;
            std::size_t dimensions{};
            for (const auto& result : results)
            {
                if (!result.contains("embedding") || !result.at("embedding").is_array()
                    || result.at("embedding").empty()) return false;
                const auto& embedding{ result.at("embedding") };
                if (dimensions && dimensions != embedding.size()) return false;
                dimensions = embedding.size();
                for (const auto& value : embedding)
                    if (!value.is_number() || !std::isfinite(value.get<double>())) return false;
            }
            return true;
        }

        nlohmann::json Execute(const std::string& model, const std::vector<std::string>& inputs,
            const hermit::public_api::HttpExecutor& send) const
        {
            hermit::public_api::HttpRequestData request;
            request.target = contract.target;
            request.content_type = "application/json";
            request.body = BuildRequest(model, inputs).dump();
            const auto reply{ send(request) };
            if (reply.status_code != 200) throw std::runtime_error{ "Embedding request failed" };
            auto response = nlohmann::json::parse(reply.body);
            if (!response.is_object() || !response.contains("data") || !AcceptResults(response.at("data"), inputs.size()))
                throw std::runtime_error{ "Invalid embedding response" };
            return response;
        }
    };
}

TEST(adapter_prototype, builds_a_batch_without_production_registration)
{
    const PrototypeEmbeddingAdapter adapter;
    EXPECT_EQ(hermit::llm::internal::FindEmbeddingContract(adapter.contract.backend, adapter.contract.target), nullptr);
    EXPECT_EQ(adapter.BuildRequest("model", { "first", "second" }),
        (nlohmann::json{ { "model", "model" }, { "input", { "first", "second" } } }));
    EXPECT_THROW(adapter.BuildRequest("", { "first" }), std::invalid_argument);
    EXPECT_THROW(adapter.BuildRequest("model", {}), std::invalid_argument);
}

TEST(adapter_prototype, checks_result_correspondence)
{
    const PrototypeEmbeddingAdapter adapter;
    EXPECT_TRUE(adapter.AcceptResults(nlohmann::json::parse(R"([{"index":1,"embedding":[1,2]},{"index":0,"embedding":[3,4]}])"), 2));
    EXPECT_FALSE(adapter.AcceptResults(nlohmann::json::parse(R"([{"index":0},{"index":0}])"), 2));
    EXPECT_FALSE(adapter.AcceptResults(nlohmann::json::parse(R"([{"index":2},{"index":0}])"), 2));
    EXPECT_FALSE(adapter.AcceptResults(nlohmann::json::parse(R"([{"index":0}])"), 2));
    EXPECT_FALSE(adapter.AcceptResults(nlohmann::json::parse(R"([{"index":0,"embedding":[1]},{"index":1,"embedding":[1,2]}])"), 2));
    EXPECT_FALSE(adapter.AcceptResults(nlohmann::json::parse(R"([{"index":0,"embedding":["x"]}])"), 1));
}

TEST(adapter_prototype, executes_only_valid_requests_and_preserves_response_order)
{
    const PrototypeEmbeddingAdapter adapter;
    int calls{};
    const hermit::public_api::HttpExecutor send = [&](const hermit::public_api::HttpRequestData& request)
    {
        ++calls;
        EXPECT_EQ(request.target, "/v1/embeddings");
        const auto body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("model"), "model");
        EXPECT_EQ(body.at("input").size(), 2U);
        return hermit::public_api::HttpResponseData{ 200, R"({"data":[{"index":1,"embedding":[2]},{"index":0,"embedding":[1]}]})" };
    };
    EXPECT_THROW(adapter.Execute("", { "a" }, send), std::invalid_argument);
    EXPECT_EQ(calls, 0);
    const auto response = adapter.Execute("model", { "a", "b" }, send);
    EXPECT_EQ(calls, 1);
    EXPECT_EQ(response.at("data").at(0).at("index"), 1);
    EXPECT_THROW(adapter.Execute("model", { "a" }, [](const auto&)
        { return hermit::public_api::HttpResponseData{ 200, R"({"data":[{"index":1,"embedding":[1]}]})" }; }), std::runtime_error);
    EXPECT_THROW(adapter.Execute("model", { "a" }, [](const auto&)
        { return hermit::public_api::HttpResponseData{ 429 }; }), std::runtime_error);
}
