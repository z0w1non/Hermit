#include <cstddef>
#include <filesystem>
#include <ios>
#include <string>
#include <string_view>

#include <gtest/gtest.h>

#include "config.hpp"
#include "filesystem.hpp"
#include "llm.hpp"

TEST(llm_backend_parameters, streams_vllm_translation_at_every_split)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.backend_connection.host = "vbackend-host";
    cfg.backend_connection.port = "8000";
    cfg.llm.model = "whisper-model";
    cfg.llm.audio_file = "speech.wav";
    cfg.llm.api_options = R"({"language":"it","stream":true})";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{ "audio-bytes" };
    } };
    const std::string events{
        "data: {\"id\":\"tr-1\",\"object\":\"chat.completion.chunk\",\"created\":1,\"model\":\"whisper-model\","
        "\"choices\":[{\"index\":0,\"delta\":{\"content\":\"Hello\"},\"finish_reason\":null}]}\r\n\r\n"
        "data: {\"id\":\"tr-1\",\"object\":\"chat.completion.chunk\",\"created\":1,\"model\":\"whisper-model\","
        "\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"stop\"}]}\n\n"
        "data: [DONE]\n\n" };
    const hermit::public_api::HttpExecutor http{ [](const auto&)
    {
        ADD_FAILURE() << "Streaming must use the stream executor";
        return hermit::public_api::HttpResponseData{};
    } };
    for (std::size_t split{}; split <= events.size(); ++split)
    {
        SCOPED_TRACE(split);
        std::string received;
        const hermit::public_api::HttpStreamExecutor stream{ [&](const auto&, const auto& handler)
        {
            EXPECT_TRUE(handler(std::string_view{ events }.substr(0, split)));
            EXPECT_TRUE(handler(std::string_view{ events }.substr(split)));
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
        } };
        const hermit::public_api::HttpStreamHandler handler{ [&](std::string_view chunk)
        {
            received.append(chunk);
            return true;
        } };
        EXPECT_TRUE(hermit::llm::TranslateVllmAudio(cfg, http, stream, reader, handler));
        EXPECT_EQ(received, events);
    }
}
