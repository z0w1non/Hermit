#ifndef HERMIT_GENERATION_HPP
#define HERMIT_GENERATION_HPP

#include <chrono>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "nlohmann/json.hpp"

#include "config.hpp"
#include "filesystem.hpp"
#include "tcp.hpp"
#include "public_http_adapter.hpp"
#include "public_types.hpp"

namespace hermit
{
    namespace sd
    {
        std::string MakePngParameters(const StableDiffusionParameters&, std::string_view, std::string_view);
        nlohmann::json MakeTxt2ImgRequest(const Config&, std::string_view, std::string_view);
        nlohmann::json MakeImg2ImgRequest(const Config&, std::string_view, std::string_view);
        nlohmann::json MakeAdetailerRequest(const Config&);
        nlohmann::json MakeAbgRemoverRequest();
        nlohmann::json MakeRequest(const Config&, std::string_view, std::string_view);
        nlohmann::json MakeRequest(const Config&, std::string_view, std::string_view, const filesystem::FileReader&);
        std::string SendRequest(const Config&, std::string_view, std::string_view);
        std::string SendRequest(const Config&, std::string_view, std::string_view, const Tcp::RequestExecutor&);
        std::string SendRequest(const Config&, std::string_view, std::string_view, const Tcp::RequestExecutor&, const filesystem::FileReader&);
        std::string SendRequest(const Config&, std::string_view, std::string_view, const public_api::HttpExecutor&);
        std::string SendRequest(const Config&, std::string_view, std::string_view, const public_api::HttpExecutor&, const filesystem::FileReader&);
        std::string ManageApi(const Config&, const public_api::HttpExecutor&);
        public_api::HttpResponseData MakeApiRequest(const Config&, const public_api::HttpExecutor&);
        public_api::HttpResponseData MakeApiRequest(const Config&, const public_api::HttpExecutor&, const filesystem::FileReader&);
        public_api::HttpStreamResponseData StreamApiRequest(const Config&, const public_api::HttpStreamExecutor&,
            const public_api::HttpStreamHandler&);
        void PerformApiWebsocket(const Config&, const public_api::WebsocketExecutor&, const filesystem::FileReader&,
            const public_api::WebsocketMessageHandler&);
        void CallGradioApi(const Config&, const public_api::HttpExecutor&, const public_api::WebsocketSessionExecutor&,
            const public_api::HttpStreamExecutor&, const public_api::WebsocketMessageHandler&,
            const filesystem::FileReader&, const public_api::BinaryStorage&);
    }
    namespace sb
    {
        std::string MakeRequestUrl(std::string_view, const SbParameters&, std::string_view);
        std::string MakeTextRequestUrl(std::string_view, std::string_view);
        std::string SendRequest(const Config&, std::string_view);
        std::string SendRequest(const Config&, std::string_view, const Tcp::RequestExecutor&);
        std::string SendRequest(const Config&, std::string_view, const public_api::HttpExecutor&);
        std::string SendPostRequest(const Config&, std::string_view);
        std::string SendPostRequest(const Config&, std::string_view, const public_api::HttpExecutor&);
        nlohmann::json GetModelsInfo(const Config&);
        nlohmann::json GetModelsInfo(const Config&, const public_api::HttpExecutor&);
        nlohmann::json RefreshModels(const Config&);
        nlohmann::json RefreshModels(const Config&, const public_api::HttpExecutor&);
        nlohmann::json GetStatus(const Config&);
        nlohmann::json GetStatus(const Config&, const public_api::HttpExecutor&);
        nlohmann::json GetPhonemes(const Config&, std::string_view);
        nlohmann::json GetPhonemes(const Config&, std::string_view, const public_api::HttpExecutor&);
        std::string GetAudio(const Config&, std::string_view);
        std::string GetAudio(const Config&, std::string_view, const Tcp::RequestExecutor&);
        std::string GetAudio(const Config&, std::string_view, const public_api::HttpExecutor&);
    }
    namespace cu
    {
        using WebsocketEventHandler = std::function<bool(std::string_view, bool)>;
        using WebsocketExecutor = std::function<void(std::string_view, std::string_view, std::string_view,
            const WebsocketEventHandler&)>;
        using WebsocketEventWriter = std::function<void(std::string_view)>;
        std::string MakeWebsocketTarget(const CuParameters&);
        void ReceiveEvents(const Config&, const WebsocketExecutor&, const WebsocketEventWriter&);
        void ReceiveEvents(const Config&, const public_api::WebsocketSessionExecutor&, const WebsocketEventWriter&);
        void ReceiveEvents(const Config&);
        void PerformApiWebsocket(const Config&, const public_api::WebsocketExecutor&, const filesystem::FileReader&,
            const public_api::WebsocketMessageHandler&);
        std::string GenerateBoundary();
        std::string MakeImageBody(std::string_view, std::string_view, std::string_view, bool);
        std::string MakeImageBody(std::string_view, std::string_view, std::string_view, const nlohmann::json&);
        std::string MakeImageContentType(std::string_view);
        void AddComfyApiHeaders(const Config&, public_api::HttpRequestData&);
        std::string UploadImage(const Config&, std::string_view, bool overwrite = true);
        std::string UploadImage(const Config&, std::string_view, bool, const Tcp::RequestExecutor&);
        std::string UploadImage(const Config&, std::string_view, bool, const public_api::HttpExecutor&);
        std::string UploadFile(const Config&, std::string_view, std::string_view, const nlohmann::json&,
            const public_api::HttpExecutor&, const filesystem::FileReader&);
        void UploadImages(const Config&, Context&);
        std::string ManageApi(const Config&, const public_api::HttpExecutor&);
        std::string ManageApi(const Config&, const public_api::HttpExecutor&, const filesystem::FileReader&);
        bool ApiReturnsBinary(const CuParameters&);
        void SendRequest(const Config&, std::string_view);
        void SendRequest(const Config&, std::string_view, const Tcp::RequestExecutor&);
        void SendRequest(const Config&, std::string_view, const Tcp::RequestExecutor&, const public_api::BinaryStorage&);
        void SendRequest(const Config&, std::string_view, const public_api::HttpExecutor&);
        void SendRequest(const Config&, std::string_view, const public_api::HttpExecutor&, const public_api::BinaryStorage&);
        void SendRequest(const Config&, std::string_view, const public_api::BinaryStorage&);
        struct GeneratedFileInfo
        {
            std::string filename;
            std::string subfolder;
            std::string type;
        };
        std::vector<GeneratedFileInfo> ReceiveGeneratedFileInfo(const Config&, std::string_view);
        std::vector<GeneratedFileInfo> ReceiveGeneratedFileInfo(const Config&, std::string_view, const Tcp::RequestExecutor&);
        using WaitFunction = std::function<void(std::chrono::milliseconds)>;
        std::vector<GeneratedFileInfo> ReceiveGeneratedFileInfo(const Config&, std::string_view, const Tcp::RequestExecutor&, const WaitFunction&);
        std::vector<GeneratedFileInfo> ReceiveGeneratedFileInfo(const Config&, std::string_view, const public_api::HttpExecutor&, const WaitFunction&);
        std::vector<GeneratedFileInfo> ReceiveGeneratedFileInfo(const Config&, std::string_view, const public_api::HttpExecutor&);
        void WriteGeneratedFiles(const Config&, const std::vector<GeneratedFileInfo>&);
        void WriteGeneratedFiles(const Config&, const std::vector<GeneratedFileInfo>&, const Tcp::RequestExecutor&);
        void WriteGeneratedFiles(const Config&, const std::vector<GeneratedFileInfo>&, const Tcp::RequestExecutor&, const public_api::BinaryStorage&);
        void WriteGeneratedFiles(const Config&, const std::vector<GeneratedFileInfo>&, const public_api::HttpExecutor&);
        void WriteGeneratedFiles(const Config&, const std::vector<GeneratedFileInfo>&, const public_api::HttpExecutor&, const public_api::BinaryStorage&);
    }
}

#endif
