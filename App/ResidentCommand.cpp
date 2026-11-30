#include "ResidentCommand.h"
#include <iiJson>
#include <iiSocietyHelper>
#include <algorithm>
#include <atomic>
#include <istream>
#include <ostream>
#include <utility>
#include <variant>

namespace calendar {
namespace {
const ii::json::Value &member(const ii::json::Value &value,std::string_view key) {
    static const ii::json::Value empty;
    const auto *object=std::get_if<ii::json::Value::Object>(&value.storage());
    if (!object) return empty;
    const auto found=object->find(key);
    return found==object->end()?empty:found->second;
}
std::string text(const ii::json::Value &value,std::string fallback={}) {
    if (const auto *result=std::get_if<std::string>(&value.storage())) return *result;
    return fallback;
}
bool boolean(const ii::json::Value &value) {
    if (const auto *result=std::get_if<bool>(&value.storage())) return *result;
    return false;
}
}
ResidentResult runResident(std::string_view prompt,const std::filesystem::path &broker,
    iiSocietyHelper::ResidentNative &client,const std::atomic_bool &cancelled) {
    const auto cancelledResult=[] { return ResidentResult{1,"The request was cancelled.\n"}; };
    if (cancelled.load()) return cancelledResult();
    if (prompt.empty() || prompt.size()>256*1024) return {2,"The prompt must contain at most 256 KiB.\n"};
    if (const auto opened=client.connect(broker); !opened)
        return cancelled.load()?cancelledResult():ResidentResult{1,opened.error()+"\n"};
    if (cancelled.load()) { client.close(); return cancelledResult(); }
    if (const auto subscribed=client.subscribe(); !subscribed)
        return cancelled.load()?cancelledResult():ResidentResult{1,subscribed.error()+"\n"};
    std::string ticket;
    for (;;) {
        const auto frame=client.receiveJson();
        if (cancelled.load()) return cancelledResult();
        if (!frame) return {1,frame.error()+"\n"};
        const auto message=ii::json::parse(*frame);
        if (!message) return {1,"The Society daemon returned invalid JSON.\n"};
        const auto type=text(member(*message,"type"));
        const auto id=text(member(*message,"id"));
        const auto &resident=member(*message,"resident");
        const auto state=text(member(resident,"state"));
        if (ticket.empty() && type=="result" && !boolean(member(*message,"accepted"))) return {1,*frame+"\n"};
        if (ticket.empty() && (type=="result" || type=="iisaccsonState") && !state.empty()) {
            if (state=="error" || state=="unavailable")
                return {1,text(member(resident,"error"),"The resident model is unavailable.")+"\n"};
            if (state=="ready") {
                const auto request=client.generate({{"user",std::string(prompt)}});
                if (!request) return cancelled.load()?cancelledResult():ResidentResult{1,request.error()+"\n"};
                ticket=*request;
            }
        } else if (!ticket.empty() && id==ticket && type=="result" && !boolean(member(*message,"accepted"))) {
            return {1,*frame+"\n"};
        } else if (!ticket.empty() && id==ticket && type=="iisaccsonEvent") {
            const auto &event=member(*message,"event");
            if (text(member(event,"kind"))=="finished") {
                const auto reason=text(member(event,"finish_reason"));
                return {(reason=="stop" || reason=="length")?0:1,*frame+"\n"};
            }
        }
    }
}
ResidentResult residentCommand(std::string_view prompt,const std::filesystem::path &broker) {
    iiSocietyHelper::ResidentNative client;
    const std::atomic_bool cancelled{false};
    return runResident(prompt,broker,client,cancelled);
}
struct ResidentRequest::State {
    std::atomic_bool cancelled{false}, alive{true}, finished{false};
    iiSocietyHelper::ResidentNative client;
};
ii::core::Result<std::shared_ptr<ResidentRequest>> ResidentRequest::start(ii::runtime::EventLoop::Sender sender,
    Submit submit,std::string prompt,std::filesystem::path broker,Completion completion) {
    if (!submit || !completion || prompt.empty() || prompt.size()>256*1024)
        return ii::core::fail(ii::core::ErrorCode::invalid_argument,"A worker, completion and bounded prompt are required");
    auto state=std::make_shared<State>();
    auto request=std::shared_ptr<ResidentRequest>(new ResidentRequest(state));
    try {
        const bool accepted=submit([state,sender,prompt=std::move(prompt),broker=std::move(broker),completion=std::move(completion)]() mutable {
            ResidentResult result{1,"The resident request failed.\n"};
            try { result=runResident(prompt,broker,state->client,state->cancelled); }
            catch (const std::exception &error) { result.text=std::string(error.what())+"\n"; }
            catch (...) {}
            state->finished.store(true);
            (void)sender.post([state,completion=std::move(completion),result=std::move(result)]() mutable {
                if (state->alive.load()) completion(std::move(result));
            });
        });
        if (!accepted) return ii::core::fail(ii::core::ErrorCode::full,"The resident request worker rejected the task");
    } catch (...) {
        return ii::core::fail(ii::core::ErrorCode::failed,"Cannot submit the resident request",std::current_exception());
    }
    return request;
}
ResidentRequest::~ResidentRequest() { state_->alive.store(false); cancel(); }
void ResidentRequest::cancel() noexcept {
    if (!state_->finished.load()) { state_->cancelled.store(true); state_->client.close(); }
}
ii::core::Result<bool> configureResidentCommand(ii::runtime::Application &app,
    std::istream &input,std::ostream &output,std::ostream &errors,const std::filesystem::path &broker) {
    const auto arguments=app.arguments();
    if (std::find(arguments.begin(),arguments.end(),"--iisaccson-stdin")==arguments.end()) return false;
    if (arguments.size()!=2) return ii::core::fail(ii::core::ErrorCode::invalid_argument,"--iisaccson-stdin accepts no other arguments");
    ii::runtime::ApplicationDriver driver;
    driver.run=[&app,&input,&output,&errors,broker](const ii::runtime::ApplicationStart &start) -> ii::core::Result<void> {
        if (auto result=start(); !result) return result;
        std::string prompt(256*1024+1,'\0');
        input.read(prompt.data(),std::streamsize(prompt.size())); prompt.resize(std::size_t(input.gcount()));
        const auto result=residentCommand(prompt,broker);
        (result.code?errors:output)<<result.text;
        return app.quit(result.code);
    };
    driver.request_close=[] { return ii::core::Result<void>{}; };
    if (auto result=app.set_driver(std::move(driver)); !result) return std::unexpected(result.error());
    return true;
}
}
