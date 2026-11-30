#pragma once
#include <iiSDKCore>
#include <filesystem>
#include <functional>
#include <iosfwd>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace calendar {
struct ResidentResult { int code; std::string text; };
ResidentResult residentCommand(std::string_view prompt, const std::filesystem::path &broker = {});

// The application supplies its worker admission and event-loop sender. The
// request owns no extra runtime or worker thread.
class ResidentRequest final {
public:
    using Submit=std::function<bool(ii::runtime::Task)>;
    using Completion=std::function<void(ResidentResult)>;
    static ii::core::Result<std::shared_ptr<ResidentRequest>> start(ii::runtime::EventLoop::Sender sender,
        Submit submit, std::string prompt, std::filesystem::path broker, Completion completion);
    ~ResidentRequest();
    ResidentRequest(const ResidentRequest &)=delete;
    ResidentRequest &operator=(const ResidentRequest &)=delete;
    void cancel() noexcept;
private:
    struct State;
    explicit ResidentRequest(std::shared_ptr<State> state) : state_(std::move(state)) {}
    std::shared_ptr<State> state_;
};

// Registers a headless driver only when this invocation explicitly requests it.
ii::core::Result<bool> configureResidentCommand(ii::runtime::Application &app,
    std::istream &input, std::ostream &output, std::ostream &errors,
    const std::filesystem::path &broker = {});
}
