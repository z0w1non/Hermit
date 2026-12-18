#include <atomic>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <iostream>
#include <iterator>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include <gtest/gtest.h>
#include <gmock/gmock.h>
#include <boost/exception/diagnostic_information.hpp>
#include <boost/program_options.hpp>
#include <boost/nowide/iostream.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/websocket.hpp>

#include "app_types.hpp"
#include "builtin.hpp"
#include "cli/command_line_models_internal.hpp"
#include "command_line.hpp"
#include "config.hpp"
#include "context.hpp"
#include "core.hpp"
#include "filesystem.hpp"
#include "errors.hpp"
#include "generation.hpp"
#include "llm.hpp"
#include "llm_types.hpp"
#include "lru.hpp"
#include "lru_impl.hpp"
#include "log.hpp"
#include "media_config.hpp"
#include "parser.hpp"
#include "runtime.hpp"
#include "stable_diffusion_config.hpp"
#include "string_utils.hpp"
#include "tcp.hpp"
#include "templates.hpp"
#include "tg_kc_config.hpp"
#include "value.hpp"
#include "core/cli_test_support.hpp"


#include "core/loopback_http_server.hpp"

TEST(ParseCommandLine, applies_backend_options)
{
    CommandLineArgs sd_args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui", "--stable-diffusion-webui-mode", "img2img", "--stable-diffusion-webui-steps", "40" };
    hermit::Config stable_diffusion_config;
    EXPECT_EQ(hermit::command_line::Parse(sd_args.argc(), sd_args.argv(), stable_diffusion_config), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(stable_diffusion_config.command_mode, hermit::CommandMode::kSd);
    EXPECT_EQ(stable_diffusion_config.stable_diffusion.mode, hermit::StableDiffusionMode::kImg2img);
    EXPECT_EQ(stable_diffusion_config.stable_diffusion.common.steps, 40);

    CommandLineArgs sb_args{ "Hermit.exe", "generate", "--backend", "style-bert-vits2", "--style-bert-vits2-language", "JP",
        "--style-bert-vits2-assist-text", "reference phrase" };
    hermit::Config sb_cfg;
    EXPECT_EQ(hermit::command_line::Parse(sb_args.argc(), sb_args.argv(), sb_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(sb_cfg.sb.language, "JP");
    EXPECT_TRUE(sb_cfg.sb.auto_split);
    EXPECT_DOUBLE_EQ(sb_cfg.sb.split_interval, 0.5);
    EXPECT_DOUBLE_EQ(sb_cfg.sb.assist_text_weight, 1.0);
    EXPECT_TRUE(sb_cfg.sb.style.empty());
    EXPECT_TRUE(sb_cfg.sb.reference_audio_path.empty());
    EXPECT_EQ(sb_cfg.sb.output_file, "{{datetime}}.wav");

    CommandLineArgs cu_args{ "Hermit.exe", "generate", "--backend", "comfyui", "--comfyui-port", "9000" };
    hermit::Config cu_cfg;
    EXPECT_EQ(hermit::command_line::Parse(cu_args.argc(), cu_args.argv(), cu_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cu_cfg.cu.host, "localhost");
    EXPECT_EQ(cu_cfg.cu.port, "9000");

    CommandLineArgs kc_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--koboldcpp-bypass-eos" };
    hermit::Config kc_cfg;
    EXPECT_EQ(hermit::command_line::Parse(kc_args.argc(), kc_args.argv(), kc_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(kc_cfg.kc.common.bypass_eos);
    EXPECT_TRUE(kc_cfg.kc.common.trim_stop);

    CommandLineArgs wrong_backend_args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui", "--koboldcpp-bypass-eos" };
    hermit::Config wrong_backend_cfg;
    EXPECT_EQ(hermit::command_line::Parse(wrong_backend_args.argc(), wrong_backend_args.argv(), wrong_backend_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, keeps_stable_diffusion_generation_defaults_in_wire_request)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui" };
    hermit::Config cfg;
    ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.stable_diffusion.common.steps, 50);
    EXPECT_EQ(cfg.stable_diffusion.common.width, 512);
    EXPECT_EQ(cfg.stable_diffusion.common.height, 512);
    const nlohmann::json request = hermit::sd::MakeRequest(cfg, "prompt", "negative");
    EXPECT_EQ(request.at("steps"), 50);
    EXPECT_EQ(request.at("width"), 512);
    EXPECT_EQ(request.at("height"), 512);
}

TEST(ParseCommandLine, requires_finite_nonnegative_style_bert_vits2_split_interval)
{
    for (const std::string value : { "0", "0.25", "600" })
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "style-bert-vits2",
            "--style-bert-vits2-split-interval", value };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_DOUBLE_EQ(cfg.sb.split_interval, std::stod(value));
    }

    for (const std::string value : { "-0.25", "nan", "inf", "-inf" })
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "style-bert-vits2",
            "--style-bert-vits2-split-interval", value };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << value;
    }
}

TEST(ParseCommandLine, validates_style_bert_vits2_language)
{
    CommandLineArgs default_args{ "Hermit.exe", "generate", "--backend", "style-bert-vits2" };
    hermit::Config default_cfg;
    ASSERT_EQ(hermit::command_line::Parse(default_args.argc(), default_args.argv(), default_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(default_cfg.sb.language.empty());

    for (const std::string value : { "JP", "EN", "ZH" })
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "style-bert-vits2", "--style-bert-vits2-language", value };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << value;
        EXPECT_EQ(cfg.sb.language, value);
    }

    for (const std::string value : { "jp", "KR", "mix" })
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "style-bert-vits2", "--style-bert-vits2-language", value };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError) << value;
    }
}

TEST(ParseCommandLine, backend_option_names_use_kebab_case)
{
    CommandLineArgs kc_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--koboldcpp-dynamic-temperature-range", "0.5" };
    hermit::Config kc_cfg;
    EXPECT_EQ(hermit::command_line::Parse(kc_args.argc(), kc_args.argv(), kc_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_DOUBLE_EQ(kc_cfg.kc.common.dynatemp_range, 0.5);

    CommandLineArgs old_kc_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--koboldcpp-dynatemp_range", "0.5" };
    hermit::Config old_kc_cfg;
    EXPECT_EQ(hermit::command_line::Parse(old_kc_args.argc(), old_kc_args.argv(), old_kc_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    hermit::Config scoped_stable_diffusion_config{};
    const auto scoped_sd_options{ hermit::command_line::MakeOptionsDescription(scoped_stable_diffusion_config, "generate", {}, "stable-diffusion-webui") };
    EXPECT_NO_THROW(scoped_sd_options.find("stable-diffusion-webui-batch-size", false, false, false));

    CommandLineArgs sd_args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui", "--stable-diffusion-webui-batch-size", "2" };
    hermit::Config stable_diffusion_config;
    EXPECT_EQ(hermit::command_line::Parse(sd_args.argc(), sd_args.argv(), stable_diffusion_config), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(stable_diffusion_config.stable_diffusion.common.batch_size, 2);

    CommandLineArgs old_sd_args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui", "--stable-diffusion-webui-batch_size", "2" };
    hermit::Config old_stable_diffusion_config;
    EXPECT_EQ(hermit::command_line::Parse(old_sd_args.argc(), old_sd_args.argv(), old_stable_diffusion_config),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, requires_positive_stable_diffusion_batch_size)
{
    for (const std::string value : { "1", "8", "9" })
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui",
            "--stable-diffusion-webui-batch-size", value };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.stable_diffusion.common.batch_size, std::stoi(value));
    }

    for (const std::string value : { "0", "-1" })
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui",
            "--stable-diffusion-webui-batch-size", value };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);
    }
}

TEST(ParseCommandLine, accepts_nonnegative_stable_diffusion_high_resolution_second_pass_steps)
{
    for (const std::string value : { "0", "1", "150", "151" })
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui",
            "--stable-diffusion-webui-high-resolution-second-pass-steps", value };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_EQ(cfg.stable_diffusion.txt2img.hr_second_pass_steps, std::stoi(value));
    }

    for (const std::string value : { "-1", "-150" })
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui",
            "--stable-diffusion-webui-high-resolution-second-pass-steps", value };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);
    }
}

TEST(ParseCommandLine, uses_descriptive_sampler_parameter_names)
{
    CommandLineArgs tg_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui",
        "--text-generation-webui-dynamic-temperature-low", "0.6",
        "--text-generation-webui-dynamic-temperature-high", "1.4",
        "--dynamic-temperature-exponent", "1.2" };
    hermit::Config tg_cfg;
    ASSERT_EQ(hermit::command_line::Parse(tg_args.argc(), tg_args.argv(), tg_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_DOUBLE_EQ(tg_cfg.tg.common.dynatemp_low, 0.6);
    EXPECT_DOUBLE_EQ(tg_cfg.tg.common.dynatemp_high, 1.4);
    EXPECT_DOUBLE_EQ(tg_cfg.tg.common.dynatemp_exponent, 1.2);
    const auto tg_request = tg_cfg.llm.backend->GetRequestForCompletions("hello", tg_cfg.llm.backend->GetMaxTokens());
    EXPECT_DOUBLE_EQ(tg_request.at("dynatemp_exponent"), 1.2);

    CommandLineArgs kc_args{ "Hermit.exe", "generate", "--backend", "koboldcpp",
        "--typical-p", "0.9", "--koboldcpp-dynamic-temperature-range", "0.5",
        "--dynamic-temperature-exponent", "1.3", "--mirostat-mode", "2",
        "--top-a", "0.4", "--top-n-sigma", "1.5" };
    hermit::Config kc_cfg;
    ASSERT_EQ(hermit::command_line::Parse(kc_args.argc(), kc_args.argv(), kc_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_DOUBLE_EQ(kc_cfg.kc.common.typical, 0.9);
    EXPECT_DOUBLE_EQ(kc_cfg.kc.common.dynatemp_range, 0.5);
    EXPECT_DOUBLE_EQ(kc_cfg.kc.common.dynatemp_exponent, 1.3);
    const auto kc_request = kc_cfg.llm.backend->GetRequestForCompletions("hello", kc_cfg.llm.backend->GetMaxTokens());
    EXPECT_DOUBLE_EQ(kc_request.at("dynatemp_exponent"), 1.3);
    EXPECT_DOUBLE_EQ(kc_cfg.kc.common.mirostat, 2.0);
    EXPECT_DOUBLE_EQ(kc_cfg.kc.common.top_a, 0.4);
    EXPECT_DOUBLE_EQ(kc_cfg.kc.common.nsigma, 1.5);

    const std::vector<std::pair<std::string, std::string>> abbreviated_options
    {
        { "text-generation-webui", "--text-generation-webui-dynatemp-low" },
        { "text-generation-webui", "--text-generation-webui-dynatemp-high" },
        { "text-generation-webui", "--text-generation-webui-dynatemp-exponent" },
        { "text-generation-webui", "--text-generation-webui-dynamic-temperature-exponent" },
        { "koboldcpp", "--koboldcpp-typical" },
        { "koboldcpp", "--koboldcpp-dynatemp-range" },
        { "koboldcpp", "--koboldcpp-dynatemp-exponent" },
        { "koboldcpp", "--koboldcpp-dynamic-temperature-exponent" },
        { "koboldcpp", "--koboldcpp-mirostat" },
        { "koboldcpp", "--koboldcpp-mirostat-mode" },
        { "text-generation-webui", "--text-generation-webui-mirostat-mode" },
        { "text-generation-webui", "--text-generation-webui-top-a" },
        { "koboldcpp", "--koboldcpp-top-a" },
        { "text-generation-webui", "--text-generation-webui-top-n-sigma" },
        { "koboldcpp", "--koboldcpp-top-n-sigma" },
        { "koboldcpp", "--koboldcpp-nsigma" }
    };
    for (const auto& [backend, option] : abbreviated_options)
    {
        CommandLineArgs obsolete_args{ "Hermit.exe", "generate", "--backend", backend, option, "1" };
        hermit::Config obsolete_cfg;
        EXPECT_EQ(hermit::command_line::Parse(obsolete_args.argc(), obsolete_args.argv(), obsolete_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << option;
    }

    for (const auto& backend : { "text-generation-webui", "koboldcpp" })
    {
        for (const auto& value : { "nan", "inf" })
        {
            CommandLineArgs invalid_args{ "Hermit.exe", "generate", "--backend", backend,
                "--dynamic-temperature-exponent", value };
            hermit::Config invalid_cfg;
            EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg),
                hermit::command_line::ParseResult::kProgramOptionsError) << backend << " " << value;
        }
    }
}

TEST(ParseCommandLine, rejects_textgen_mirostat_with_dynamic_temperature)
{
    CommandLineArgs incompatible_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui",
        "--mirostat-mode", "2", "--text-generation-webui-dynamic-temperature" };
    hermit::Config incompatible_cfg;
    EXPECT_EQ(hermit::command_line::Parse(incompatible_args.argc(), incompatible_args.argv(), incompatible_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs mirostat_only_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--mirostat-mode", "2" };
    hermit::Config mirostat_only_cfg;
    EXPECT_EQ(hermit::command_line::Parse(mirostat_only_args.argc(), mirostat_only_args.argv(), mirostat_only_cfg),
        hermit::command_line::ParseResult::kSuccess);

    CommandLineArgs dynamic_temperature_only_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui",
        "--text-generation-webui-dynamic-temperature" };
    hermit::Config dynamic_temperature_only_cfg;
    EXPECT_EQ(hermit::command_line::Parse(dynamic_temperature_only_args.argc(), dynamic_temperature_only_args.argv(), dynamic_temperature_only_cfg),
        hermit::command_line::ParseResult::kSuccess);

    const std::filesystem::path config_path{ std::filesystem::current_path() / "textgen-sampler-conflict.ini" };
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove(path); }
    } cleanup{ config_path };
    {
        std::ofstream config{ config_path };
        ASSERT_TRUE(config.is_open());
        config << "mirostat-mode=2\ntext-generation-webui-dynamic-temperature=true\n";
    }
    CommandLineArgs incompatible_ini_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--config",
        config_path.string() };
    hermit::Config incompatible_ini_cfg;
    EXPECT_EQ(hermit::command_line::Parse(incompatible_ini_args.argc(), incompatible_ini_args.argv(), incompatible_ini_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, scopes_textgen_output_pacing_to_completions_streaming)
{
    CommandLineArgs streaming_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui",
        "--text-generation-webui-max-tokens-per-second", "20", "--text-generation-webui-stream" };
    hermit::Config streaming_cfg;
    EXPECT_EQ(hermit::command_line::Parse(streaming_args.argc(), streaming_args.argv(), streaming_cfg),
        hermit::command_line::ParseResult::kSuccess);

    CommandLineArgs non_streaming_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui",
        "--text-generation-webui-max-tokens-per-second", "20" };
    hermit::Config non_streaming_cfg;
    EXPECT_EQ(hermit::command_line::Parse(non_streaming_args.argc(), non_streaming_args.argv(), non_streaming_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs chat_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--generation-mode",
        "chat-completions", "--text-generation-webui-max-tokens-per-second", "20" };
    hermit::Config chat_cfg;
    EXPECT_EQ(hermit::command_line::Parse(chat_args.argc(), chat_args.argv(), chat_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, gives_explicit_stable_diffusion_sampler_index_the_selector)
{
    CommandLineArgs index_args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui",
        "--stable-diffusion-webui-sampler-index", "Euler" };
    hermit::Config index_cfg;
    ASSERT_EQ(hermit::command_line::Parse(index_args.argc(), index_args.argv(), index_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(index_cfg.stable_diffusion.common.sampler_name.empty());
    EXPECT_EQ(index_cfg.stable_diffusion.common.sampler_index, "Euler");

    CommandLineArgs conflict_args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui",
        "--stable-diffusion-webui-sampler-name", "Euler a", "--stable-diffusion-webui-sampler-index", "Euler" };
    hermit::Config conflict_cfg;
    EXPECT_EQ(hermit::command_line::Parse(conflict_args.argc(), conflict_args.argv(), conflict_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, uses_automatic1111_api_defaults_for_inpainting_options)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui" };
    hermit::Config cfg;
    ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.stable_diffusion.img2img.inpainting_fill, 0);
    EXPECT_TRUE(cfg.stable_diffusion.img2img.inpaint_full_res);
    EXPECT_EQ(cfg.stable_diffusion.img2img.inpaint_full_res_padding, 0);
}

TEST(ParseCommandLine, rejects_backend_requests_that_lose_results_or_have_no_effect)
{
    for (const auto& [option, value] : std::vector<std::pair<std::string, std::string>>{
        { "text-generation-webui-response-count", "2" }, { "text-generation-webui-truncation-length", "512" },
        { "backend-port", "65536" }, { "backend-port", "0" } })
    {
        const std::string backend = option.starts_with("text-generation-webui-") ? "text-generation-webui" : "ollama";
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend, "--" + option, value };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << option << "=" << value;
    }

    CommandLineArgs no_images_args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui",
        "--stable-diffusion-webui-send-images=false" };
    hermit::Config no_images_cfg;
    EXPECT_EQ(hermit::command_line::Parse(no_images_args.argc(), no_images_args.argv(), no_images_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs valid_truncation_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui",
        "--text-generation-webui-truncation-length", "513" };
    hermit::Config valid_truncation_cfg;
    EXPECT_EQ(hermit::command_line::Parse(valid_truncation_args.argc(), valid_truncation_args.argv(), valid_truncation_cfg),
        hermit::command_line::ParseResult::kSuccess);
}

TEST(ParseCommandLine, uses_automatic1111_high_resolution_defaults)
{
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui" };
    hermit::Config cfg;
    ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_DOUBLE_EQ(cfg.stable_diffusion.txt2img.hr_scale, 2.0);
    EXPECT_TRUE(cfg.stable_diffusion.txt2img.hr_upscaler.empty());
}

TEST(ParseCommandLine, uses_descriptive_style_bert_vits2_parameter_names)
{
    CommandLineArgs default_args{ "Hermit.exe", "generate", "--backend", "style-bert-vits2" };
    hermit::Config default_cfg;
    ASSERT_EQ(hermit::command_line::Parse(default_args.argc(), default_args.argv(), default_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_DOUBLE_EQ(default_cfg.sb.sdp_ratio, 0.2);
    EXPECT_DOUBLE_EQ(default_cfg.sb.noise, 0.6);
    EXPECT_DOUBLE_EQ(default_cfg.sb.noisew, 0.8);

    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "style-bert-vits2",
        "--style-bert-vits2-stochastic-duration-predictor-ratio", "0.35",
        "--style-bert-vits2-noise", "0.45",
        "--style-bert-vits2-stochastic-duration-predictor-noise-scale", "0.7" };
    hermit::Config cfg;
    ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_DOUBLE_EQ(cfg.sb.sdp_ratio, 0.35);
    EXPECT_DOUBLE_EQ(cfg.sb.noise, 0.45);
    EXPECT_DOUBLE_EQ(cfg.sb.noisew, 0.7);

    for (const auto* obsolete_option : { "--style-bert-vits2-sdp-ratio", "--style-bert-vits2-noisew" })
    {
        CommandLineArgs obsolete_args{ "Hermit.exe", "generate", "--backend", "style-bert-vits2", obsolete_option, "0.5" };
        hermit::Config obsolete_cfg;
        EXPECT_EQ(hermit::command_line::Parse(obsolete_args.argc(), obsolete_args.argv(), obsolete_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << obsolete_option;
    }
}

TEST(ParseCommandLine, configures_style_bert_vits2_text_input)
{
    CommandLineArgs default_args{ "Hermit.exe", "generate", "--backend", "style-bert-vits2" };
    hermit::Config default_cfg;
    ASSERT_EQ(hermit::command_line::Parse(default_args.argc(), default_args.argv(), default_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(default_cfg.sb.text.empty());
    EXPECT_EQ(default_cfg.sb.text_file, "text");

    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "style-bert-vits2",
        "--style-bert-vits2-text", "inline voice" };
    hermit::Config cfg;
    ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.sb.text, "inline voice");
}

TEST(ParseCommandLine, shares_tail_free_sampling_when_backend_semantics_match)
{
    for (const auto& backend : { "text-generation-webui", "koboldcpp" })
    {
        CommandLineArgs default_args{ "Hermit.exe", "generate", "--backend", backend };
        hermit::Config default_cfg;
        ASSERT_EQ(hermit::command_line::Parse(default_args.argc(), default_args.argv(), default_cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_DOUBLE_EQ(backend == std::string("text-generation-webui") ? default_cfg.tg.common.tfs : default_cfg.kc.common.tfs, 1.0);
        if (backend == std::string("text-generation-webui"))
        {
            EXPECT_EQ(default_cfg.tg.common.sampler_priority, (std::vector<std::string>{
                "repetition_penalty", "presence_penalty", "frequency_penalty", "dry", "top_n_sigma", "temperature",
                "dynamic_temperature", "quadratic_sampling", "top_k", "top_p", "typical_p", "epsilon_cutoff",
                "eta_cutoff", "tfs", "top_a", "min_p", "adaptive_p", "mirostat", "xtc",
                "encoder_repetition_penalty", "no_repeat_ngram" }));
        }

        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend, "--tail-free-sampling", "0.65" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_DOUBLE_EQ(backend == std::string("text-generation-webui") ? cfg.tg.common.tfs : cfg.kc.common.tfs, 0.65);
    }

    for (const auto& [backend, option] : std::vector<std::pair<std::string, std::string>>{
        { "text-generation-webui", "--text-generation-webui-tfs" }, { "koboldcpp", "--koboldcpp-tfs" },
        { "text-generation-webui", "--tfs" }, { "koboldcpp", "--tfs" } })
    {
        CommandLineArgs obsolete_args{ "Hermit.exe", "generate", "--backend", backend, option, "0.5" };
        hermit::Config obsolete_cfg;
        EXPECT_EQ(hermit::command_line::Parse(obsolete_args.argc(), obsolete_args.argv(), obsolete_cfg), hermit::command_line::ParseResult::kProgramOptionsError) << option;
    }

    for (const auto& value : { "-0.1", "1.1", "nan" })
    {
        CommandLineArgs invalid_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--tail-free-sampling", value };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg), hermit::command_line::ParseResult::kProgramOptionsError) << value;
    }

    CommandLineArgs unsupported_args{ "Hermit.exe", "generate", "--backend", "ollama", "--tail-free-sampling", "0.5" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, shares_top_a_and_top_n_sigma_with_backend_defaults)
{
    for (const auto& [backend, expected_top_a, expected_top_n_sigma] : std::vector<std::tuple<std::string, double, double>>{
        { "text-generation-webui", 0.0, 0.0 }, { "koboldcpp", 1.0, 0.0 } })
    {
        CommandLineArgs default_args{ "Hermit.exe", "generate", "--backend", backend };
        hermit::Config default_cfg;
        ASSERT_EQ(hermit::command_line::Parse(default_args.argc(), default_args.argv(), default_cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_DOUBLE_EQ(backend == "text-generation-webui" ? default_cfg.tg.common.top_a : default_cfg.kc.common.top_a, expected_top_a);
        EXPECT_DOUBLE_EQ(backend == "text-generation-webui" ? default_cfg.tg.common.top_n_sigma : default_cfg.kc.common.nsigma, expected_top_n_sigma);
        const nlohmann::json default_request = default_cfg.llm.backend->GetRequestForCompletions(
            "hello", default_cfg.llm.backend->GetMaxTokens());
        EXPECT_FALSE(default_request.contains(backend == "text-generation-webui" ? "top_n_sigma" : "nsigma"));

        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend, "--top-a", "2.5", "--top-n-sigma", "2.5" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_DOUBLE_EQ(backend == "text-generation-webui" ? cfg.tg.common.top_a : cfg.kc.common.top_a, 2.5);
        EXPECT_DOUBLE_EQ(backend == "text-generation-webui" ? cfg.tg.common.top_n_sigma : cfg.kc.common.nsigma, 2.5);
    }

    for (const auto& [backend, option] : std::vector<std::pair<std::string, std::string>>{
        { "text-generation-webui", "--text-generation-webui-top-a" },
        { "koboldcpp", "--koboldcpp-top-a" },
        { "text-generation-webui", "--text-generation-webui-top-n-sigma" },
        { "koboldcpp", "--koboldcpp-top-n-sigma" } })
    {
        CommandLineArgs obsolete_args{ "Hermit.exe", "generate", "--backend", backend, option, "1" };
        hermit::Config obsolete_cfg;
        EXPECT_EQ(hermit::command_line::Parse(obsolete_args.argc(), obsolete_args.argv(), obsolete_cfg), hermit::command_line::ParseResult::kProgramOptionsError) << option;
    }

    for (const auto& option : { "--top-a", "--top-n-sigma" })
    {
        for (const auto& value : { "-0.1", "nan" })
        {
            CommandLineArgs invalid_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", option, value };
            hermit::Config invalid_cfg;
            EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg), hermit::command_line::ParseResult::kProgramOptionsError) << option << " " << value;
        }
        CommandLineArgs unsupported_args{ "Hermit.exe", "generate", "--backend", "ollama", option, "1" };
        hermit::Config unsupported_cfg;
        EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg), hermit::command_line::ParseResult::kProgramOptionsError) << option;
    }
}

TEST(ParseCommandLine, shares_generation_seed_across_text_backends)
{
    const std::vector<std::string> backends{
        "text-generation-webui", "koboldcpp", "lm-studio", "llama-cpp", "vllm", "ollama"
    };
    for (const auto& backend : backends)
    {
        SCOPED_TRACE(backend);
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend, "--seed", "42" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << backend;
        ASSERT_TRUE(cfg.text_generation.seed.has_value()) << backend;
        EXPECT_EQ(*cfg.text_generation.seed, 42) << backend;
        hermit::SetSeed(cfg);
        EXPECT_EQ(cfg.tg.common.seed, 42) << backend;
        EXPECT_EQ(cfg.kc.common.sampler_seed, 42) << backend;
        const auto request{ cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens()) };
        const auto& request_body{ request.is_array() ? request.at(0) : request };
        ASSERT_TRUE(request_body.is_object()) << request.dump();
        if (backend == "koboldcpp") EXPECT_EQ(request_body.at("sampler_seed"), 42);
        else if (backend == "ollama") EXPECT_EQ(request_body.at("options").at("seed"), 42);
        else EXPECT_EQ(request_body.at("seed"), 42);
    }

    for (const auto& backend : backends)
    {
        SCOPED_TRACE(backend);
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend, "--random-seed", "731" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << backend;
        hermit::SetSeed(cfg);
        EXPECT_EQ(cfg.seed, 731);
        const auto request{ cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens()) };
        const auto& request_body{ request.is_array() ? request.at(0) : request };
        ASSERT_TRUE(request_body.is_object()) << request.dump();
        if (backend == "koboldcpp") EXPECT_EQ(request_body.at("sampler_seed"), 731);
        else if (backend == "ollama") EXPECT_EQ(request_body.at("options").at("seed"), 731);
        else EXPECT_EQ(request_body.at("seed"), 731);
    }

    for (const auto& backend : backends)
    {
        for (const auto& value : { "0", "1000000", "-1" })
        {
            CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend, "--seed", value };
            hermit::Config cfg;
            EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
                hermit::command_line::ParseResult::kProgramOptionsError) << backend << " " << value;
        }
    }

    for (const auto& command : { "completions", "chat-completions" })
    {
        const std::string request_json{ command == std::string_view{ "completions" }
            ? R"({"prompt":"hello"})" : R"({"messages":[{"role":"user","content":"hello"}]})" };
        for (const auto& backend : backends)
        {
            CommandLineArgs args{ "Hermit.exe", command, "create", "--backend", backend,
                "--request-json", request_json, "--seed", "42" };
            hermit::Config cfg;
            ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess)
                << command << " " << backend;
            const nlohmann::json request = nlohmann::json::parse(cfg.llm.api_options);
            ASSERT_TRUE(request.is_object()) << command << " " << backend << " " << request.dump();
            EXPECT_EQ(request.at("seed"), 42) << command << " " << backend;
        }
    }

    CommandLineArgs incompatible_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--seed", "42", "--random-seed", "7" };
    hermit::Config incompatible_cfg;
    EXPECT_EQ(hermit::command_line::Parse(incompatible_args.argc(), incompatible_args.argv(), incompatible_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs request_incompatible_args{ "Hermit.exe", "chat-completions", "create", "--backend", "vllm",
        "--request-json", R"({"messages":[{"role":"user","content":"hello"}]})", "--seed", "42", "--random-seed", "7" };
    hermit::Config request_incompatible_cfg;
    EXPECT_EQ(hermit::command_line::Parse(request_incompatible_args.argc(), request_incompatible_args.argv(), request_incompatible_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs image_backend_args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui", "--seed", "42" };
    hermit::Config image_backend_cfg;
    ASSERT_EQ(hermit::command_line::Parse(image_backend_args.argc(), image_backend_args.argv(), image_backend_cfg),
        hermit::command_line::ParseResult::kSuccess);
    hermit::SetSeed(image_backend_cfg);
    EXPECT_EQ(image_backend_cfg.stable_diffusion.common.seed, 42);

    CommandLineArgs fixed_iteration_seed_args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui", "--random-seed", "731" };
    hermit::Config fixed_iteration_seed_cfg;
    ASSERT_EQ(hermit::command_line::Parse(fixed_iteration_seed_args.argc(), fixed_iteration_seed_args.argv(), fixed_iteration_seed_cfg),
        hermit::command_line::ParseResult::kSuccess);
    hermit::SetSeed(fixed_iteration_seed_cfg);
    EXPECT_EQ(fixed_iteration_seed_cfg.stable_diffusion.common.seed, 731);

    CommandLineArgs legacy_image_seed_args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui",
        "--stable-diffusion-webui-seed", "42" };
    hermit::Config legacy_image_seed_cfg;
    EXPECT_EQ(hermit::command_line::Parse(legacy_image_seed_args.argc(), legacy_image_seed_args.argv(), legacy_image_seed_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    for (const auto& value : { "0", "1000000", "-1" })
    {
        CommandLineArgs invalid_image_seed_args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui", "--seed", value };
        hermit::Config invalid_image_seed_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_image_seed_args.argc(), invalid_image_seed_args.argv(), invalid_image_seed_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << value;
    }
    for (const auto& value : { "0", "1000000", "-2" })
    {
        CommandLineArgs invalid_iteration_seed_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--random-seed", value };
        hermit::Config invalid_iteration_seed_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_iteration_seed_args.argc(), invalid_iteration_seed_args.argv(), invalid_iteration_seed_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << value;
    }

    for (int iteration{}; iteration < 8; ++iteration)
    {
        hermit::Config random_seed_cfg;
        random_seed_cfg.seed = -1;
        random_seed_cfg.random_seed_explicit = true;
        hermit::SetSeed(random_seed_cfg);
        EXPECT_GE(random_seed_cfg.tg.common.seed, 1);
        EXPECT_LE(random_seed_cfg.tg.common.seed, 999999);
        EXPECT_EQ(random_seed_cfg.kc.common.sampler_seed, random_seed_cfg.tg.common.seed);
        EXPECT_EQ(random_seed_cfg.stable_diffusion.common.seed, random_seed_cfg.tg.common.seed);
    }

    CommandLineArgs backend_defaults_args{ "Hermit.exe", "generate", "--backend", "ollama" };
    hermit::Config backend_defaults_cfg;
    ASSERT_EQ(hermit::command_line::Parse(backend_defaults_args.argc(), backend_defaults_args.argv(), backend_defaults_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_FALSE(backend_defaults_cfg.random_seed_explicit);
    hermit::SetSeed(backend_defaults_cfg);
    EXPECT_EQ(backend_defaults_cfg.tg.common.seed, -1);
    EXPECT_EQ(backend_defaults_cfg.kc.common.sampler_seed, -1);

    CommandLineArgs explicit_random_args{ "Hermit.exe", "generate", "--backend", "ollama", "--random-seed", "-1" };
    hermit::Config explicit_random_cfg;
    ASSERT_EQ(hermit::command_line::Parse(explicit_random_args.argc(), explicit_random_args.argv(), explicit_random_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(explicit_random_cfg.random_seed_explicit);
    hermit::SetSeed(explicit_random_cfg);
    EXPECT_GE(explicit_random_cfg.kc.common.sampler_seed, 1);
    EXPECT_LE(explicit_random_cfg.kc.common.sampler_seed, 999999);

    CommandLineArgs responses_args{ "Hermit.exe", "responses", "create", "--backend", "llama-cpp",
        "--request-json", R"({"model":"m","input":"hi"})", "--seed", "42" };
    hermit::Config responses_cfg;
    EXPECT_EQ(hermit::command_line::Parse(responses_args.argc(), responses_args.argv(), responses_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, shares_frequency_penalty_only_when_backend_semantics_match)
{
    const std::vector<std::string> backends{
        "text-generation-webui", "lm-studio", "llama-cpp", "vllm", "ollama"
    };
    for (const auto& backend : backends)
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend, "--frequency-penalty", "0.75" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << backend;
        if (backend == "ollama")
        {
            const auto body = cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens());
            EXPECT_DOUBLE_EQ(body.at("options").at("frequency_penalty"), 0.75);
        }
        else
        {
            EXPECT_DOUBLE_EQ(cfg.tg.common.frequency_penalty, 0.75);
        }
    }

    for (const auto& command : { "completions", "chat-completions" })
    {
        const std::string request_json{ command == std::string_view{ "completions" }
            ? R"({"prompt":"hello"})" : R"({"messages":[{"role":"user","content":"hello"}]})" };
        for (const auto& backend : backends)
        {
            CommandLineArgs args{ "Hermit.exe", command, "create", "--backend", backend,
                "--request-json", request_json, "--frequency-penalty", "-1.25" };
            hermit::Config cfg;
            ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess)
                << command << " " << backend;
            EXPECT_DOUBLE_EQ(nlohmann::json::parse(cfg.llm.api_options).at("frequency_penalty"), -1.25);
        }
    }

    for (const auto& command : { "native-chat", "native-generate" })
    {
        CommandLineArgs args{ "Hermit.exe", command, "create", "--backend", "ollama",
            "--request-json", command == std::string_view{ "native-chat" }
                ? R"({"messages":[{"role":"user","content":"hello"}],"options":{"temperature":0.4}})"
                : R"({"prompt":"hello","options":{"temperature":0.4}})",
            "--frequency-penalty", "2" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << command;
        const auto body = nlohmann::json::parse(cfg.llm.api_options);
        EXPECT_DOUBLE_EQ(body.at("options").at("frequency_penalty"), 2.0);
        EXPECT_DOUBLE_EQ(body.at("options").at("temperature"), 0.4);
    }

    for (const auto& value : { "-2.01", "2.01", "nan", "inf" })
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--frequency-penalty", value };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError) << value;
    }

    CommandLineArgs unsupported_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--frequency-penalty", "0.5" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
    CommandLineArgs obsolete_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui",
        "--text-generation-webui-frequency-penalty", "0.5" };
    hermit::Config obsolete_cfg;
    EXPECT_EQ(hermit::command_line::Parse(obsolete_args.argc(), obsolete_args.argv(), obsolete_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, accepts_frequency_penalty_range_endpoints)
{
    for (const std::string value : { "-2", "2" })
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "ollama", "--frequency-penalty", value };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << value;
        EXPECT_DOUBLE_EQ(*cfg.text_generation.frequency_penalty, std::stod(value));
    }
}

TEST(ParseCommandLine, rejects_frequency_penalty_outside_supported_create_scopes)
{
    for (const std::string backend : { "koboldcpp", "lm-studio", "llama-cpp", "ollama" })
    {
        CommandLineArgs args{ "Hermit.exe", "responses", "create", "--backend", backend, "--request-json",
            R"({"model":"penalty-model","input":"hello"})", "--frequency-penalty", "0.5" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << "responses backend: " << backend;
    }
    for (const std::string backend : { "text-generation-webui", "koboldcpp", "lm-studio", "llama-cpp", "vllm", "ollama" })
    {
        CommandLineArgs args{ "Hermit.exe", "messages", "create", "--backend", backend, "--request-json",
            R"({"model":"penalty-model","max_tokens":32,"messages":[{"role":"user","content":"hello"}]})",
            "--frequency-penalty", "0.5" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << "messages backend: " << backend;
    }
    for (const std::string backend : { "lm-studio", "koboldcpp" })
    {
        CommandLineArgs args{ "Hermit.exe", "native-chat", "create", "--backend", backend, "--request-json",
            R"({"model":"penalty-model","input":"hello"})", "--frequency-penalty", "0.5" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << "native-chat backend: " << backend;
    }
}

TEST(ParseCommandLine, shares_presence_penalty_across_all_text_generation_interfaces)
{
    const std::vector<std::string> backends{
        "text-generation-webui", "koboldcpp", "lm-studio", "llama-cpp", "vllm", "ollama"
    };
    for (const auto& backend : backends)
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", backend, "--presence-penalty", "0.65" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << backend;
        const auto body = cfg.llm.backend->GetRequestForCompletions("hello", cfg.llm.backend->GetMaxTokens());
        const auto& effective_body = body.is_array() ? body.at(0) : body;
        if (backend == "ollama") EXPECT_DOUBLE_EQ(effective_body.at("options").at("presence_penalty"), 0.65);
        else EXPECT_DOUBLE_EQ(effective_body.at("presence_penalty"), 0.65);
    }

    for (const auto& command : { "completions", "chat-completions" })
    {
        const std::string request_json{ command == std::string_view{ "completions" }
            ? R"({"prompt":"hello"})" : R"({"messages":[{"role":"user","content":"hello"}]})" };
        for (const auto& backend : backends)
        {
            CommandLineArgs args{ "Hermit.exe", command, "create", "--backend", backend,
                "--request-json", request_json, "--presence-penalty", "-1.25" };
            hermit::Config cfg;
            ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess)
                << command << " " << backend;
            EXPECT_DOUBLE_EQ(nlohmann::json::parse(cfg.llm.api_options).at("presence_penalty"), -1.25);
        }
    }

    for (const auto& command : { "native-chat", "native-generate" })
    {
        CommandLineArgs args{ "Hermit.exe", command, "create", "--backend", "ollama",
            "--request-json", command == std::string_view{ "native-chat" }
                ? R"({"messages":[{"role":"user","content":"hello"}],"options":{"temperature":0.4}})"
                : R"({"prompt":"hello","options":{"temperature":0.4}})",
            "--presence-penalty", "2" };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << command;
        const auto body = nlohmann::json::parse(cfg.llm.api_options);
        EXPECT_DOUBLE_EQ(body.at("options").at("presence_penalty"), 2.0);
        EXPECT_DOUBLE_EQ(body.at("options").at("temperature"), 0.4);
    }

    for (const auto& value : { "-2.01", "2.01", "nan" })
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--presence-penalty", value };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError) << value;
    }

    CommandLineArgs obsolete_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui",
        "--text-generation-webui-presence-penalty", "0.5" };
    hermit::Config obsolete_cfg;
    EXPECT_EQ(hermit::command_line::Parse(obsolete_args.argc(), obsolete_args.argv(), obsolete_cfg), hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, accepts_presence_penalty_range_endpoints)
{
    for (const std::string value : { "-2", "2" })
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "llama-cpp", "--presence-penalty", value };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess) << value;
        EXPECT_DOUBLE_EQ(*cfg.text_generation.presence_penalty, std::stod(value));
    }
}

TEST(ParseCommandLine, rejects_presence_penalty_outside_registered_operations)
{
    for (const std::string backend : { "koboldcpp", "lm-studio", "llama-cpp", "ollama" })
    {
        CommandLineArgs args{ "Hermit.exe", "responses", "create", "--backend", backend, "--request-json",
            R"({"model":"messages-model","input":"hello"})", "--presence-penalty", "0.5" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << "responses backend: " << backend;
    }
    for (const std::string backend : { "text-generation-webui", "koboldcpp", "lm-studio", "llama-cpp", "vllm", "ollama" })
    {
        CommandLineArgs args{ "Hermit.exe", "messages", "create", "--backend", backend, "--request-json",
            R"({"model":"messages-model","max_tokens":32,"messages":[{"role":"user","content":"hello"}]})",
            "--presence-penalty", "0.5" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << "messages backend: " << backend;
    }
    CommandLineArgs lmstudio_native_args{ "Hermit.exe", "native-chat", "create", "--backend", "lm-studio",
        "--request-json", R"({"model":"messages-model","input":"hello"})", "--presence-penalty", "0.5" };
    hermit::Config lmstudio_native_cfg;
    EXPECT_EQ(hermit::command_line::Parse(lmstudio_native_args.argc(), lmstudio_native_args.argv(), lmstudio_native_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, shares_repetition_penalty_range_when_backend_semantics_match)
{
    for (const auto& [backend, expected] : std::vector<std::pair<std::string, double>>{
        { "text-generation-webui", 1.0 }, { "koboldcpp", 1.0 } })
    {
        CommandLineArgs defaults{ "Hermit.exe", "generate", "--backend", backend };
        hermit::Config cfg;
        ASSERT_EQ(hermit::command_line::Parse(defaults.argc(), defaults.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
        EXPECT_DOUBLE_EQ(backend == "text-generation-webui" ? cfg.tg.common.repetition_penalty : cfg.kc.common.rep_pen, expected);
        EXPECT_EQ(backend == "text-generation-webui" ? cfg.tg.common.repetition_penalty_range : cfg.kc.common.rep_pen_range, 0);
        const nlohmann::json default_request = cfg.llm.backend->GetRequestForCompletions(
            "hello", cfg.llm.backend->GetMaxTokens());
        EXPECT_FALSE(default_request.contains(backend == "text-generation-webui" ? "repetition_penalty" : "rep_pen"));
        EXPECT_FALSE(default_request.contains(backend == "text-generation-webui" ? "repetition_penalty_range" : "rep_pen_range"));
    }

    CommandLineArgs koboldcpp_args{ "Hermit.exe", "generate", "--backend", "koboldcpp",
        "--repetition-penalty", "1.15", "--repetition-penalty-range", "256" };
    hermit::Config koboldcpp_cfg;
    EXPECT_EQ(hermit::command_line::Parse(koboldcpp_args.argc(), koboldcpp_args.argv(), koboldcpp_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_DOUBLE_EQ(koboldcpp_cfg.kc.common.rep_pen, 1.15);

    EXPECT_EQ(koboldcpp_cfg.kc.common.rep_pen_range, 256);

    CommandLineArgs textgen_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui",
        "--repetition-penalty", "0.8", "--repetition-penalty-range", "128" };
    hermit::Config textgen_cfg;
    EXPECT_EQ(hermit::command_line::Parse(textgen_args.argc(), textgen_args.argv(), textgen_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_DOUBLE_EQ(textgen_cfg.tg.common.repetition_penalty, 0.8);

    EXPECT_EQ(textgen_cfg.tg.common.repetition_penalty_range, 128);

    for (const auto& [backend, obsolete_option] : std::vector<std::pair<std::string, std::string>>{
        { "koboldcpp", "--koboldcpp-repetition-penalty" },
        { "text-generation-webui", "--text-generation-webui-repetition-penalty" },
        { "koboldcpp", "--koboldcpp-repetition-penalty-range" },
        { "text-generation-webui", "--text-generation-webui-repetition-penalty-range" } })
    {
        CommandLineArgs obsolete_args{ "Hermit.exe", "generate", "--backend", backend, obsolete_option, "64" };
        hermit::Config obsolete_cfg;
        EXPECT_EQ(hermit::command_line::Parse(obsolete_args.argc(), obsolete_args.argv(), obsolete_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << obsolete_option;
    }

    CommandLineArgs unsupported_args{ "Hermit.exe", "generate", "--backend", "ollama",
        "--repetition-penalty-range", "64" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs negative_args{ "Hermit.exe", "generate", "--backend", "koboldcpp",
        "--repetition-penalty-range", "-1" };
    hermit::Config negative_cfg;
    EXPECT_EQ(hermit::command_line::Parse(negative_args.argc(), negative_args.argv(), negative_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs unsupported_coefficient{ "Hermit.exe", "generate", "--backend", "ollama", "--repetition-penalty", "1.2" };
    hermit::Config unsupported_coefficient_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_coefficient.argc(), unsupported_coefficient.argv(), unsupported_coefficient_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs koboldcpp_below_minimum{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--repetition-penalty", "0.8" };
    hermit::Config koboldcpp_below_minimum_cfg;
    EXPECT_EQ(hermit::command_line::Parse(koboldcpp_below_minimum.argc(), koboldcpp_below_minimum.argv(), koboldcpp_below_minimum_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    CommandLineArgs textgen_non_finite{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--repetition-penalty", "nan" };
    hermit::Config textgen_non_finite_cfg;
    EXPECT_EQ(hermit::command_line::Parse(textgen_non_finite.argc(), textgen_non_finite.argv(), textgen_non_finite_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);

    for (const std::string value : { "0", "-0.5" })
    {
        CommandLineArgs invalid_textgen_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui",
            "--repetition-penalty", value };
        hermit::Config invalid_textgen_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_textgen_args.argc(), invalid_textgen_args.argv(), invalid_textgen_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << value;
    }
}

TEST(ParseCommandLine, accepts_explicit_false_for_default_true_boolean_options)
{
    CommandLineArgs text_generation_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui",
        "--text-generation-webui-sampling-enabled", "false" };
    hermit::Config text_generation_config;
    EXPECT_EQ(hermit::command_line::Parse(text_generation_args.argc(), text_generation_args.argv(), text_generation_config),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_FALSE(text_generation_config.tg.common.do_sample);

    CommandLineArgs koboldcpp_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--koboldcpp-trim-stop", "false" };
    hermit::Config koboldcpp_config;
    EXPECT_EQ(hermit::command_line::Parse(koboldcpp_args.argc(), koboldcpp_args.argv(), koboldcpp_config),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_FALSE(koboldcpp_config.kc.common.trim_stop);

    CommandLineArgs stable_diffusion_args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui",
        "--stable-diffusion-webui-send-images", "false" };
    hermit::Config stable_diffusion_config;
    EXPECT_EQ(hermit::command_line::Parse(stable_diffusion_args.argc(), stable_diffusion_args.argv(), stable_diffusion_config),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, separates_sd_common_and_img2img_seed_resize_options)
{
    CommandLineArgs args
    {
        "Hermit.exe", "generate", "--backend", "stable-diffusion-webui", "--stable-diffusion-webui-mode", "img2img",
        "--stable-diffusion-webui-seed-resize-from-height", "512",
        "--stable-diffusion-webui-seed-resize-from-width", "768",
        "--stable-diffusion-webui-img2img-seed-resize-from-height", "640",
        "--stable-diffusion-webui-img2img-seed-resize-from-width", "896"
    };
    hermit::Config cfg;
    const hermit::command_line::ParseResult result{ hermit::command_line::Parse(args.argc(), args.argv(), cfg) };

    EXPECT_EQ(result, hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.stable_diffusion.common.seed_resize_from_h, 512);
    EXPECT_EQ(cfg.stable_diffusion.common.seed_resize_from_w, 768);
    EXPECT_EQ(cfg.stable_diffusion.img2img.seed_resize_from_h, 640);
    EXPECT_EQ(cfg.stable_diffusion.img2img.seed_resize_from_w, 896);
}

TEST(ParseCommandLine, uses_descriptive_stable_diffusion_webui_options)
{
    CommandLineArgs args
    {
        "Hermit.exe", "generate", "--backend", "stable-diffusion-webui", "--stable-diffusion-webui-prompt", "portrait",
        "--stable-diffusion-webui-adetailer-enable", "--stable-diffusion-webui-adetailer-model", "face.pt",
        "--stable-diffusion-webui-adetailer-prompt", "detail", "--stable-diffusion-webui-adetailer-negative-prompt", "blur",
        "--stable-diffusion-webui-enable-high-resolution",
        "--stable-diffusion-webui-high-resolution-scale", "2", "--stable-diffusion-webui-high-resolution-upscaler", "Lanczos",
        "--stable-diffusion-webui-high-resolution-second-pass-steps", "12",
        "--stable-diffusion-webui-high-resolution-resize-width", "1280",
        "--stable-diffusion-webui-high-resolution-resize-height", "1536",
        "--stable-diffusion-webui-seed-resize-from-height", "512", "--stable-diffusion-webui-seed-resize-from-width", "768",
        "--stable-diffusion-webui-negative-guidance-minimum-sigma", "2", "--stable-diffusion-webui-sigma-churn", "3",
        "--stable-diffusion-webui-sigma-maximum", "4", "--stable-diffusion-webui-sigma-minimum", "5",
        "--stable-diffusion-webui-sigma-noise", "6"
    };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_TRUE(cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.ad_enable);
    EXPECT_EQ(cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.args1.ad_model, "face.pt");
    EXPECT_EQ(cfg.stable_diffusion.txt2img.hr_resize_x, 1280);
    EXPECT_EQ(cfg.stable_diffusion.common.s_min_uncond, 2);
    EXPECT_EQ(cfg.stable_diffusion.common.s_tmax, 4);
    EXPECT_EQ(cfg.stable_diffusion.common.s_tmin, 5);
    EXPECT_EQ(cfg.stable_diffusion.common.s_noise, 6);

    CommandLineArgs img2img_args
    {
        "Hermit.exe", "generate", "--backend", "stable-diffusion-webui", "--stable-diffusion-webui-mode", "img2img",
        "--stable-diffusion-webui-initial-images", "input.png", "--stable-diffusion-webui-img2img-seed-resize-from-height", "640",
        "--stable-diffusion-webui-img2img-seed-resize-from-width", "896", "--stable-diffusion-webui-inpaint-full-resolution",
        "--stable-diffusion-webui-inpaint-full-resolution-padding", "32"
    };
    hermit::Config img2img_cfg;
    ASSERT_EQ(hermit::command_line::Parse(img2img_args.argc(), img2img_args.argv(), img2img_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(img2img_cfg.stable_diffusion.img2img.init_images, (std::vector<std::string>{ "input.png" }));
    EXPECT_EQ(img2img_cfg.stable_diffusion.img2img.seed_resize_from_h, 640);
    EXPECT_EQ(img2img_cfg.stable_diffusion.img2img.seed_resize_from_w, 896);
    EXPECT_EQ(img2img_cfg.stable_diffusion.img2img.inpaint_full_res_padding, 32);
}

TEST(ParseCommandLine, rejects_stable_diffusion_options_without_upstream_effective_fields)
{
    const std::vector<std::string> options{
        "--stable-diffusion-webui-do-not-save-samples",
        "--stable-diffusion-webui-do-not-save-grid",
        "--stable-diffusion-webui-comments",
        "--stable-diffusion-webui-first-pass-image",
        "--stable-diffusion-webui-high-resolution-checkpoint-name",
        "--stable-diffusion-webui-latent-mask"
    };
    for (const auto& option : options)
    {
        CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui", option, "unsupported" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << option;
    }
}

TEST(ParseCommandLine, rejects_combined_stable_diffusion_mask_blur_with_axis_values)
{
    for (const std::vector<std::string> args : {
        std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui", "--stable-diffusion-webui-mode", "img2img",
            "--stable-diffusion-webui-mask-blur", "5", "--stable-diffusion-webui-mask-blur-x", "9" },
        std::vector<std::string>{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui", "--stable-diffusion-webui-mode", "img2img",
            "--stable-diffusion-webui-mask-blur-y", "7", "--stable-diffusion-webui-mask-blur", "5" }
    })
    {
        CommandLineArgs cli{ args };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(cli.argc(), cli.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError);
    }
}

TEST(ParseCommandLine, rejects_stable_diffusion_options_for_inactive_generation_mode)
{
    const std::vector<std::vector<std::string>> incompatible_options
    {
        { "txt2img", "--stable-diffusion-webui-initial-images", "input.png" },
        { "txt2img", "--stable-diffusion-webui-img2img-target", "/custom/img2img" },
        { "img2img", "--stable-diffusion-webui-enable-high-resolution" },
        { "img2img", "--stable-diffusion-webui-txt2img-target", "/custom/txt2img" }
    };
    for (const auto& incompatible : incompatible_options)
    {
        std::vector<std::string> argv{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui",
            "--stable-diffusion-webui-mode", incompatible[0] };
        argv.insert(argv.end(), incompatible.begin() + 1, incompatible.end());
        CommandLineArgs args{ argv };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << incompatible[0] << " " << incompatible[1];
    }

    const std::filesystem::path config_path{ std::filesystem::current_path() / "runtime-sdwebui-mode-option-scope.ini" };
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove(path); }
    } cleanup{ config_path };
    {
        std::ofstream config{ config_path };
        ASSERT_TRUE(config.is_open());
        config << "stable-diffusion-webui-initial-images=input.png\n";
    }
    CommandLineArgs ini_args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui",
        "--stable-diffusion-webui-mode", "txt2img", "--config", config_path.string() };
    hermit::Config ini_cfg;
    EXPECT_EQ(hermit::command_line::Parse(ini_args.argc(), ini_args.argv(), ini_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, shares_guidance_scale_across_text_and_image_generation)
{
    CommandLineArgs text_default_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui" };
    hermit::Config text_default_cfg;
    ASSERT_EQ(hermit::command_line::Parse(text_default_args.argc(), text_default_args.argv(), text_default_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_DOUBLE_EQ(text_default_cfg.tg.common.guidance_scale, 1.0);

    CommandLineArgs text_args{ "Hermit.exe", "generate", "--backend", "text-generation-webui", "--guidance-scale", "1.5" };
    hermit::Config text_cfg;
    ASSERT_EQ(hermit::command_line::Parse(text_args.argc(), text_args.argv(), text_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_DOUBLE_EQ(text_cfg.tg.common.guidance_scale, 1.5);

    CommandLineArgs image_default_args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui" };
    hermit::Config image_default_cfg;
    ASSERT_EQ(hermit::command_line::Parse(image_default_args.argc(), image_default_args.argv(), image_default_cfg),
        hermit::command_line::ParseResult::kSuccess);
    EXPECT_DOUBLE_EQ(image_default_cfg.stable_diffusion.common.cfg_scale, 7.0);
    EXPECT_FALSE(image_default_cfg.stable_diffusion.img2img.image_cfg_scale.has_value());

    CommandLineArgs image_args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui",
        "--stable-diffusion-webui-mode", "img2img",
        "--guidance-scale", "8", "--stable-diffusion-webui-image-guidance-scale", "0.75" };
    hermit::Config image_cfg;
    ASSERT_EQ(hermit::command_line::Parse(image_args.argc(), image_args.argv(), image_cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_DOUBLE_EQ(image_cfg.stable_diffusion.common.cfg_scale, 8.0);
    ASSERT_TRUE(image_cfg.stable_diffusion.img2img.image_cfg_scale.has_value());
    EXPECT_DOUBLE_EQ(*image_cfg.stable_diffusion.img2img.image_cfg_scale, 0.75);

    for (const std::string value : { "nan", "inf", "-inf" })
    {
        CommandLineArgs invalid_args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui",
            "--stable-diffusion-webui-image-guidance-scale", value };
        hermit::Config invalid_cfg;
        EXPECT_EQ(hermit::command_line::Parse(invalid_args.argc(), invalid_args.argv(), invalid_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << value;
    }

    const std::vector<std::pair<std::string, std::string>> obsolete_options
    {
        { "text-generation-webui", "--text-generation-webui-guidance-scale" },
        { "stable-diffusion-webui", "--stable-diffusion-webui-cfg-scale" },
        { "stable-diffusion-webui", "--stable-diffusion-webui-image-cfg-scale" }
    };
    for (const auto& [backend, obsolete_option] : obsolete_options)
    {
        CommandLineArgs obsolete_args{ "Hermit.exe", "generate", "--backend", backend, obsolete_option, "1" };
        hermit::Config obsolete_cfg;
        EXPECT_EQ(hermit::command_line::Parse(obsolete_args.argc(), obsolete_args.argv(), obsolete_cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << obsolete_option;
    }

    CommandLineArgs unsupported_args{ "Hermit.exe", "generate", "--backend", "koboldcpp", "--guidance-scale", "1" };
    hermit::Config unsupported_cfg;
    EXPECT_EQ(hermit::command_line::Parse(unsupported_args.argc(), unsupported_args.argv(), unsupported_cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, rejects_abbreviated_stable_diffusion_webui_options)
{
    const std::vector<std::pair<std::string, bool>> obsolete_options
    {
        { "--stable-diffusion-webui-ad-enable", false },
        { "--stable-diffusion-webui-ad-model", true },
        { "--stable-diffusion-webui-ad-prompt", true },
        { "--stable-diffusion-webui-ad-negative-prompt", true },
        { "--stable-diffusion-webui-init-images", true },
        { "--stable-diffusion-webui-enable-hr", false },
        { "--stable-diffusion-webui-firstpass-image", true },
        { "--stable-diffusion-webui-hr-scale", true },
        { "--stable-diffusion-webui-hr-upscaler", true },
        { "--stable-diffusion-webui-hr-second-pass-steps", true },
        { "--stable-diffusion-webui-hr-resize-x", true },
        { "--stable-diffusion-webui-hr-resize-y", true },
        { "--stable-diffusion-webui-hr-checkpoint-name", true },
        { "--stable-diffusion-webui-seed-resize-from-h", true },
        { "--stable-diffusion-webui-seed-resize-from-w", true },
        { "--stable-diffusion-webui-img2img-seed-resize-from-h", true },
        { "--stable-diffusion-webui-img2img-seed-resize-from-w", true },
        { "--stable-diffusion-webui-inpaint-full-res", false },
        { "--stable-diffusion-webui-inpaint-full-res-padding", true },
        { "--stable-diffusion-webui-s-min-uncond", true },
        { "--stable-diffusion-webui-s-churn", true },
        { "--stable-diffusion-webui-s-tmax", true },
        { "--stable-diffusion-webui-s-tmin", true },
        { "--stable-diffusion-webui-s-noise", true }
    };
    for (const auto& [name, takes_value] : obsolete_options)
    {
        std::vector<std::string> argv{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui", "--stable-diffusion-webui-prompt", "portrait", name };
        if (takes_value) argv.emplace_back("1");
        CommandLineArgs args{ argv };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kProgramOptionsError)
            << name;
    }

    CommandLineArgs obsolete_function_index
    {
        "Hermit.exe", "stable-diffusion-api", "gradio", "--stable-diffusion-api-gradio-fn-index", "3",
        "--stable-diffusion-api-options", "[\"prompt\"]"
    };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(obsolete_function_index.argc(), obsolete_function_index.argv(), cfg),
        hermit::command_line::ParseResult::kProgramOptionsError);
}

TEST(ParseCommandLine, accepts_stable_diffusion_webui_generation_options)
{
    CommandLineArgs args
    {
        "Hermit.exe", "generate", "--backend", "stable-diffusion-webui",
        "--stable-diffusion-webui-generation-options", R"({"custom_extension_field":true})",
        "--http-headers", R"({"X-Proxy-Token":"image-generation"})"
    };
    hermit::Config cfg;
    EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg), hermit::command_line::ParseResult::kSuccess);
    EXPECT_EQ(cfg.stable_diffusion.generation_options, R"({"custom_extension_field":true})");
    EXPECT_EQ(cfg.http_headers, R"({"X-Proxy-Token":"image-generation"})");
}


TEST(ParseCommandLine, rejects_duplicate_generation_json_options)
{
    for (const auto option : { "--stable-diffusion-webui-override-settings", "--stable-diffusion-webui-script-args" })
    {
        const char* value = std::string_view{ option }.ends_with("script-args")
            ? R"([{"x":1,"x":2}])" : R"({"nested":{"x":1,"x":2}})";
        CommandLineArgs args{ "hermit", "generate", "--backend", "stable-diffusion-webui", option, value, "--config", "" };
        hermit::Config cfg;
        EXPECT_EQ(hermit::command_line::Parse(args.argc(), args.argv(), cfg),
            hermit::command_line::ParseResult::kProgramOptionsError) << option;
    }
}
