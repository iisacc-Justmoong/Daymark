#include "ResidentCommand.h"
#include <iiSDKCore>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstring>
#include <filesystem>
#include <future>
#include <sstream>
#include <string>
#include <thread>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace fs=std::filesystem;
static std::string readFrame(int fd) {
    unsigned char header[4]; assert(::recv(fd,header,4,MSG_WAITALL)==4);
    const auto size=(unsigned(header[0])<<24)|(unsigned(header[1])<<16)|(unsigned(header[2])<<8)|unsigned(header[3]);
    assert(size>0 && size<512*1024);
    std::string body(size,'\0'); assert(::recv(fd,body.data(),size,MSG_WAITALL)==ssize_t(size)); return body;
}
static void sendFrame(int fd,const std::string &body) {
    const auto size=unsigned(body.size());
    const unsigned char header[]{static_cast<unsigned char>(size>>24),static_cast<unsigned char>(size>>16),
                                 static_cast<unsigned char>(size>>8),static_cast<unsigned char>(size)};
    assert(::send(fd,header,4,0)==4); assert(::send(fd,body.data(),body.size(),0)==ssize_t(body.size()));
}
static std::string field(const std::string &body,const std::string &key) {
    const auto marker="\""+key+"\":\""; const auto start=body.find(marker);
    assert(start!=std::string::npos); const auto value=start+marker.size(); const auto end=body.find('"',value);
    assert(end!=std::string::npos); return body.substr(value,end-value);
}
int main() {
    const auto root=fs::path(CALENDAR_TEST_RESOURCES)/("resident-calendar-"+std::to_string(::getpid()));
    assert(fs::create_directory(root)); assert(::chmod(root.c_str(),0700)==0);
    const auto path=root/"backend.sock"; const int server=::socket(AF_UNIX,SOCK_STREAM,0); assert(server>=0);
    sockaddr_un address{}; address.sun_family=AF_UNIX; assert(path.string().size()<sizeof(address.sun_path));
    std::strcpy(address.sun_path,path.c_str());
    assert(::bind(server,reinterpret_cast<sockaddr *>(&address),sizeof(address))==0);
    assert(::chmod(path.c_str(),0600)==0); assert(::listen(server,1)==0);
    std::jthread daemon([&] {
        const int peer=::accept(server,nullptr,nullptr); assert(peer>=0);
        sendFrame(peer,R"({"type":"state","state":{}})");
        const auto subscription=readFrame(peer); assert(subscription.find("iisaccsonSubscribe")!=std::string::npos);
        const auto subscriptionId=field(subscription,"id");
        sendFrame(peer,"{\"type\":\"result\",\"id\":\""+subscriptionId+"\",\"accepted\":true,\"resident\":{\"state\":\"loading\"}}");
        sendFrame(peer,R"({"type":"iisaccsonState","resident":{"state":"ready"}})");
        const auto request=readFrame(peer); assert(request.find("iisaccsonGenerate")!=std::string::npos);
        assert(request.find("calendar prompt")!=std::string::npos);
        const auto id=field(request,"id");
        sendFrame(peer,"{\"type\":\"result\",\"id\":\""+id+"\",\"accepted\":true}");
        sendFrame(peer,"{\"type\":\"iisaccsonEvent\",\"id\":\""+id+"\",\"event\":{\"kind\":\"finished\",\"finish_reason\":\"stop\",\"text\":\"fixture answer\"}}");
        ::close(peer);
    });
    std::istringstream input("calendar prompt"); std::ostringstream output,error;
    ii::runtime::Application app({"Calendar","--iisaccson-stdin"});
    const auto configured=calendar::configureResidentCommand(app,input,output,error,root);
    assert(configured && *configured); const auto exit=app.exec(); assert(exit && *exit==0);
    assert(output.str().find("fixture answer")!=std::string::npos); assert(error.str().empty());
    daemon.join();
    std::jthread failedDaemon([&] {
        const int peer=::accept(server,nullptr,nullptr); assert(peer>=0);
        const auto subscription=readFrame(peer); const auto subscriptionId=field(subscription,"id");
        sendFrame(peer,"{\"type\":\"result\",\"id\":\""+subscriptionId+"\",\"accepted\":true,\"resident\":{\"state\":\"error\",\"error\":\"memory unavailable\"}}");
        ::close(peer);
    });
    const auto failed=calendar::residentCommand("hello",root);
    assert(failed.code!=0 && failed.text.find("memory unavailable")!=std::string::npos);
    failedDaemon.join();

    ii::runtime::Runtime workers(ii::runtime::RuntimeOptions{.workers=1,.capacity=4});
    ii::runtime::EventLoop loop;
    std::jthread asyncDaemon([&] {
        const int peer=::accept(server,nullptr,nullptr); assert(peer>=0);
        const auto subscription=readFrame(peer); const auto subscriptionId=field(subscription,"id");
        sendFrame(peer,"{\"type\":\"result\",\"id\":\""+subscriptionId+"\",\"accepted\":true,\"resident\":{\"state\":\"ready\"}}");
        const auto request=readFrame(peer); assert(request.find("async prompt")!=std::string::npos);
        const auto id=field(request,"id");
        sendFrame(peer,"{\"type\":\"result\",\"id\":\""+id+"\",\"accepted\":true}");
        sendFrame(peer,"{\"type\":\"iisaccsonEvent\",\"id\":\""+id+"\",\"event\":{\"kind\":\"finished\",\"finish_reason\":\"stop\",\"text\":\"async answer\"}}");
        ::close(peer);
    });
    calendar::ResidentResult answer{1,{}};
    const auto submit=[&](ii::runtime::Task task) { return bool(workers.post(std::move(task))); };
    auto async=calendar::ResidentRequest::start(loop.sender(),submit,"async prompt",root,[&](calendar::ResidentResult value) {
        answer=std::move(value); loop.request_stop();
    });
    assert(async); loop.run(); assert(answer.code==0 && answer.text.find("async answer")!=std::string::npos);
    asyncDaemon.join();

    ii::runtime::EventLoop cancelLoop; std::promise<void> listening; auto listeningFuture=listening.get_future();
    std::jthread cancelledDaemon([&] {
        const int peer=::accept(server,nullptr,nullptr); assert(peer>=0);
        const auto subscription=readFrame(peer); const auto subscriptionId=field(subscription,"id");
        sendFrame(peer,"{\"type\":\"result\",\"id\":\""+subscriptionId+"\",\"accepted\":true,\"resident\":{\"state\":\"loading\"}}");
        listening.set_value(); char byte{}; assert(::recv(peer,&byte,1,0)==0); ::close(peer);
    });
    calendar::ResidentResult cancelled{0,{}};
    auto pending=calendar::ResidentRequest::start(cancelLoop.sender(),submit,"cancel prompt",root,[&](calendar::ResidentResult value) {
        cancelled=std::move(value); cancelLoop.request_stop();
    });
    assert(pending); listeningFuture.get(); (*pending)->cancel(); cancelLoop.run();
    assert(cancelled.code!=0 && cancelled.text.find("cancelled")!=std::string::npos);
    cancelledDaemon.join();

    ii::runtime::EventLoop lateLoop; bool delivered=false;
    std::jthread lateDaemon([&] {
        const int peer=::accept(server,nullptr,nullptr); assert(peer>=0);
        const auto subscription=readFrame(peer); const auto subscriptionId=field(subscription,"id");
        sendFrame(peer,"{\"type\":\"result\",\"id\":\""+subscriptionId+"\",\"accepted\":true,\"resident\":{\"state\":\"ready\"}}");
        const auto request=readFrame(peer); const auto id=field(request,"id");
        sendFrame(peer,"{\"type\":\"iisaccsonEvent\",\"id\":\""+id+"\",\"event\":{\"kind\":\"finished\",\"finish_reason\":\"stop\",\"text\":\"late\"}}");
        ::close(peer);
    });
    auto late=calendar::ResidentRequest::start(lateLoop.sender(),submit,"late prompt",root,[&](calendar::ResidentResult) { delivered=true; });
    assert(late); assert(workers.wait_idle()); late->reset(); (void)lateLoop.poll(); assert(!delivered);
    lateDaemon.join();
    const auto rejected=calendar::ResidentRequest::start(lateLoop.sender(),[](ii::runtime::Task) {return false;},
        "rejected",root,[](calendar::ResidentResult) {});
    assert(!rejected && rejected.error().code==ii::core::ErrorCode::full);
    workers.request_stop(); assert(workers.join());
    ::close(server); fs::remove(path); fs::remove(root);

    std::istringstream ordinaryInput; std::ostringstream ordinaryOutput,ordinaryError;
    ii::runtime::Application ordinary({"Calendar"});
    const auto skipped=calendar::configureResidentCommand(ordinary,ordinaryInput,ordinaryOutput,ordinaryError);
    assert(skipped && !*skipped);
    ii::runtime::Application invalid({"Calendar","--iisaccson-stdin","other"});
    assert(!calendar::configureResidentCommand(invalid,ordinaryInput,ordinaryOutput,ordinaryError));
    const auto missing=calendar::residentCommand("hello",root); assert(missing.code!=0);
    const auto empty=calendar::residentCommand("",root); assert(empty.code==2);
}
