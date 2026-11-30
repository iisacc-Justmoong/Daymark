#include "BrowserOAuth.h"
#include <iiJson>
#include <curl/curl.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <limits>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <utility>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace daymark {
namespace {
#ifdef _WIN32
using Socket = SOCKET;
constexpr Socket invalidSocket = INVALID_SOCKET;
void closeSocket(Socket value) { if (value != invalidSocket) closesocket(value); }
void initSockets() { static const bool initialized = [] { WSADATA data{}; return WSAStartup(MAKEWORD(2,2), &data) == 0; }(); if (!initialized) throw std::runtime_error("Could not initialize loopback networking"); }
#else
using Socket = int;
constexpr Socket invalidSocket = -1;
void closeSocket(Socket value) { if (value != invalidSocket) close(value); }
void initSockets() {}
#endif
class SocketGuard final {
public:
    explicit SocketGuard(Socket value = invalidSocket) : value_(value) {}
    ~SocketGuard() { closeSocket(value_); }
    SocketGuard(const SocketGuard&) = delete;
    SocketGuard& operator=(const SocketGuard&) = delete;
    Socket get() const { return value_; }
    Socket release() { return std::exchange(value_, invalidSocket); }
private:
    Socket value_;
};
std::string formEncode(std::string_view value) {
    constexpr char hex[] = "0123456789ABCDEF"; std::string result;
    for (unsigned char c : value) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' || c == '~') result += static_cast<char>(c);
        else { result += '%'; result += hex[c >> 4]; result += hex[c & 15]; }
    }
    return result;
}
std::size_t appendBody(char* bytes, std::size_t size, std::size_t count, void* context) noexcept {
    auto& body = *static_cast<std::string*>(context);
    if (size && count > (std::numeric_limits<std::size_t>::max)() / size) return 0;
    const auto length = size * count;
    if (length > 65536 - body.size()) return 0;
    try { body.append(bytes, length); return length; } catch (...) { return 0; }
}

// Interpret only the provider's bounded error code. Error descriptions may
// contain account data or secrets and are deliberately discarded.
std::string oauthErrorCode(const ii::json::Value::Object& object) {
    const auto found = object.find("error");
    if (found == object.end()) return {};
    const auto value = found->second.get<std::string>();
    return value && value->get().size() <= 128 ? value->get() : std::string{};
}
[[noreturn]] void raiseOAuthFailure(std::string_view code, OAuthProviderIssue fallback = OAuthProviderIssue::Unknown) {
    if (code == "access_denied") throw OAuthDenied();
    throw OAuthProviderError(code.empty() ? fallback : classifyOAuthProviderIssue(code));
}
[[noreturn]] void rejectOAuthResponse(const std::string& response, long status) {
    const auto parsed = ii::json::parse(response);
    if (parsed) if (const auto object = parsed->get<ii::json::Value::Object>()) {
        const auto code = oauthErrorCode(object->get());
        if (!code.empty()) raiseOAuthFailure(code);
    }
    raiseOAuthFailure({}, status == 429 || status >= 500 ? OAuthProviderIssue::Temporary : OAuthProviderIssue::Unknown);
}
// Fixed HTTPS token endpoints, bounded responses and no redirect of credentials.
std::string tokenPost(const OAuthConfig& config, const std::string& body) {
    static const auto initialized = curl_global_init(CURL_GLOBAL_DEFAULT);
    if (initialized != CURLE_OK) throw std::runtime_error("OAuth network initialization failed");
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), &curl_easy_cleanup);
    if (!curl) throw std::runtime_error("OAuth network unavailable");
    const char* url = config.provider == OAuthProvider::Google ? "https://oauth2.googleapis.com/token" : "https://login.microsoftonline.com/common/oauth2/v2.0/token";
    std::string response;
    auto set = [&](CURLoption option, auto value) { if (curl_easy_setopt(curl.get(), option, value) != CURLE_OK) throw std::runtime_error("OAuth request configuration failed"); };
    set(CURLOPT_URL, url); set(CURLOPT_POSTFIELDS, body.c_str()); set(CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));
    set(CURLOPT_FOLLOWLOCATION, 0L); set(CURLOPT_SSL_VERIFYPEER, 1L); set(CURLOPT_SSL_VERIFYHOST, 2L);
    set(CURLOPT_PROTOCOLS_STR, "https"); set(CURLOPT_CONNECTTIMEOUT_MS, 10000L); set(CURLOPT_TIMEOUT_MS, 30000L); set(CURLOPT_NOSIGNAL, 1L);
    set(CURLOPT_WRITEFUNCTION, &appendBody); set(CURLOPT_WRITEDATA, &response);
    if (curl_easy_perform(curl.get()) != CURLE_OK) throw std::runtime_error("Could not reach the authorization service");
    long status = 0;
    if (curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &status) != CURLE_OK)
        throw std::runtime_error("Could not inspect the authorization response");
    if (status != 200) rejectOAuthResponse(response, status);
    return response;
}
struct TokenReply { std::string access, refresh; std::chrono::seconds lifetime{}; };
TokenReply parseReply(const std::string& response) {
    const auto parsed = ii::json::parse(response);
    if (!parsed) throw std::runtime_error("Invalid authorization response");
    const auto object = parsed->get<ii::json::Value::Object>();
    if (!object) throw std::runtime_error("Invalid authorization response");
    if (object->get().contains("error")) raiseOAuthFailure(oauthErrorCode(object->get()));
    const auto text = [&](std::string_view key) {
        const auto item = object->get().find(key);
        if (item == object->get().end()) return std::string{};
        const auto value = item->second.get<std::string>();
        return value ? value->get() : std::string{};
    };
    const auto expires = object->get().find("expires_in"); std::uint64_t seconds = 0;
    if (expires != object->get().end()) {
        if (const auto value = std::get_if<std::uint64_t>(&expires->second.storage())) seconds = *value;
        else if (const auto value = std::get_if<std::int64_t>(&expires->second.storage()); value && *value > 0) seconds = static_cast<std::uint64_t>(*value);
    }
    TokenReply result{text("access_token"), text("refresh_token"), std::chrono::seconds(seconds)};
    if (result.access.empty() || result.access.size() > 16384 || seconds == 0 || seconds > 86400 || result.refresh.size() > 16384)
        throw std::runtime_error("Invalid authorization response");
    return result;
}
std::string clientForm(const OAuthConfig& config) {
    auto body = "client_id=" + formEncode(config.clientId);
    if (!config.clientSecret.empty()) body += "&client_secret=" + formEncode(config.clientSecret);
    return body;
}
}

// Token refresh is serialized so concurrent calendar requests use one identity.
struct OAuthTokens::Impl {
    OAuthConfig config;
    std::string access, refresh;
    std::chrono::steady_clock::time_point expires;
    OAuthPost post;
    OAuthRefreshSink sink;
    bool dirty = false;
    std::mutex mutex;
};
OAuthTokens::OAuthTokens(std::unique_ptr<Impl> value) : impl_(std::move(value)) {}
OAuthTokens::~OAuthTokens() = default;
void OAuthTokens::retainRefreshToken(OAuthRefreshSink sink) {
    if (!sink) throw std::invalid_argument("A secure credential sink is required");
    std::lock_guard lock(impl_->mutex);
    if (impl_->refresh.empty()) throw std::runtime_error("Calendar authorization cannot be restored; reconnect the account");
    try { sink(impl_->refresh); }
    catch (...) { throw std::runtime_error("Could not protect calendar authorization"); }
    impl_->sink = std::move(sink); impl_->dirty = false;
}
std::shared_ptr<OAuthTokens> OAuthTokens::restore(OAuthConfig config, std::string refresh, OAuthRefreshSink sink, OAuthPost post) {
    if ((config.provider != OAuthProvider::Google && config.provider != OAuthProvider::Microsoft) ||
        config.clientId.empty() || refresh.empty() || refresh.size() > 16384 || !sink ||
        std::any_of(refresh.begin(), refresh.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; }))
        throw std::invalid_argument("Invalid saved calendar authorization");
    auto tokens = std::make_unique<Impl>();
    tokens->config = std::move(config); tokens->refresh = std::move(refresh); tokens->sink = std::move(sink);
    tokens->post = post ? std::move(post) : OAuthPost(tokenPost);
    return std::shared_ptr<OAuthTokens>(new OAuthTokens(std::move(tokens)));
}
std::string OAuthTokens::accessToken() {
    std::lock_guard lock(impl_->mutex);
    if (impl_->dirty) {
        try { impl_->sink(impl_->refresh); impl_->dirty = false; }
        catch (...) { throw std::runtime_error("Could not protect calendar authorization"); }
    }
    if (std::chrono::steady_clock::now() + std::chrono::seconds(30) < impl_->expires) return impl_->access;
    if (impl_->refresh.empty()) throw std::runtime_error("Calendar authorization expired; reconnect the account");
    auto reply = parseReply(impl_->post(impl_->config, clientForm(impl_->config) + "&grant_type=refresh_token&refresh_token=" + formEncode(impl_->refresh)));
    impl_->access = std::move(reply.access);
    // Preserve the successful exchange in memory even if secure storage fails;
    // a retry must save the rotated refresh token before returning this access token.
    impl_->expires = std::chrono::steady_clock::now() + reply.lifetime;
    if (!reply.refresh.empty() && reply.refresh != impl_->refresh) {
        impl_->refresh = std::move(reply.refresh);
        if (impl_->sink) {
            impl_->dirty = true;
            try { impl_->sink(impl_->refresh); impl_->dirty = false; }
            catch (...) { throw std::runtime_error("Could not protect calendar authorization"); }
        }
    }
    return impl_->access;
}
struct BrowserOAuth::Impl {
    OAuthConfig config; OAuthPost post; Socket listener = invalidSocket; std::string state, verifier, redirect, url;
    std::atomic_bool cancelled{false}, started{false};
    ~Impl() { closeSocket(listener); }
};
BrowserOAuth::BrowserOAuth(OAuthConfig config, OAuthPost post) : impl_(std::make_unique<Impl>()) {
    if ((config.provider != OAuthProvider::Google && config.provider != OAuthProvider::Microsoft) || config.clientId.empty())
        throw std::invalid_argument("OAuth client is not configured");
    initSockets(); SocketGuard listener(socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
    if (listener.get() == invalidSocket) throw std::runtime_error("Could not open the local authorization listener");
#ifdef _WIN32
    if (!SetHandleInformation(reinterpret_cast<HANDLE>(listener.get()), HANDLE_FLAG_INHERIT, 0))
        throw std::runtime_error("Could not protect the local authorization listener");
#else
    if (listener.get() >= FD_SETSIZE || fcntl(listener.get(), F_SETFD, FD_CLOEXEC) == -1)
        throw std::runtime_error("Could not protect the local authorization listener");
#endif
    sockaddr_in address{}; address.sin_family = AF_INET; address.sin_addr.s_addr = htonl(INADDR_LOOPBACK); address.sin_port = 0;
    if (bind(listener.get(), reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 || listen(listener.get(), 4) != 0)
        throw std::runtime_error("Could not bind the local authorization listener");
#ifdef _WIN32
    int size = sizeof(address);
#else
    socklen_t size = sizeof(address);
#endif
    if (getsockname(listener.get(), reinterpret_cast<sockaddr*>(&address), &size) != 0) throw std::runtime_error("Could not inspect the local authorization listener");
    impl_->config = std::move(config); impl_->post = post ? std::move(post) : OAuthPost(tokenPost); impl_->state = oauthRandom(); impl_->verifier = oauthRandom();
    const auto host = impl_->config.provider == OAuthProvider::Google ? "127.0.0.1" : "localhost";
    impl_->redirect = std::string("http://") + host + ":" + std::to_string(ntohs(address.sin_port)) + "/callback";
    impl_->url = authorizationUrl(impl_->config, impl_->redirect, impl_->state, pkceChallenge(impl_->verifier));
    impl_->listener = listener.release();
}
BrowserOAuth::~BrowserOAuth() = default;
const std::string& BrowserOAuth::url() const noexcept { return impl_->url; }
const std::string& BrowserOAuth::redirectUri() const noexcept { return impl_->redirect; }
void BrowserOAuth::cancel() noexcept { impl_->cancelled.store(true); }
std::shared_ptr<OAuthTokens> BrowserOAuth::complete() {
    if (impl_->started.exchange(true)) throw std::runtime_error("OAuth attempt was already consumed");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(3);
    std::string code;
    while (!impl_->cancelled.load() && std::chrono::steady_clock::now() < deadline) {
        fd_set read; FD_ZERO(&read); FD_SET(impl_->listener, &read); timeval timeout{0,250000};
        const auto ready = select(static_cast<int>(impl_->listener + 1), &read, nullptr, nullptr, &timeout);
        if (ready < 0) throw std::runtime_error("The local authorization listener failed");
        if (!ready) continue;
        SocketGuard client(accept(impl_->listener, nullptr, nullptr));
        if (client.get() == invalidSocket) continue;
#ifdef _WIN32
        DWORD recvTimeout = 2000;
        setsockopt(client.get(), SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&recvTimeout), sizeof(recvTimeout));
#else
        timeval recvTimeout{2,0}; setsockopt(client.get(), SOL_SOCKET, SO_RCVTIMEO, &recvTimeout, sizeof(recvTimeout));
#endif
#ifdef SO_NOSIGPIPE
        int noSigPipe = 1; setsockopt(client.get(), SOL_SOCKET, SO_NOSIGPIPE, &noSigPipe, sizeof(noSigPipe));
#endif
        std::array<char, 8193> request{}; std::size_t total = 0;
        while (total < request.size()-1) {
            const auto received = recv(client.get(), request.data()+total, static_cast<int>(request.size()-1-total), 0);
            if (received <= 0) break;
            total += static_cast<std::size_t>(received);
            if (std::string_view(request.data(), total).find("\r\n") != std::string_view::npos) break;
        }
        const auto count = total;
        bool accepted = false, declined = false;
        std::optional<OAuthProviderIssue> providerFailure;
        if (count > 0) {
            const std::string_view line(request.data(), static_cast<std::size_t>(count));
            const auto end = line.find(" HTTP/1.");
            if (line.starts_with("GET ") && end != line.npos) {
                try { code = callbackCode(line.substr(4, end-4), impl_->state); accepted = true; }
                catch (const OAuthDenied&) { declined = true; }
                catch (const OAuthProviderError& error) { providerFailure = error.issue(); }
                catch (const std::exception&) {}
            }
        }
        const std::string reply = accepted
            ? "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\nCache-Control: no-store\r\nConnection: close\r\n\r\nAuthorization received. Return to Daymark to finish connecting."
            : "HTTP/1.1 400 Bad Request\r\nContent-Type: text/plain\r\nCache-Control: no-store\r\nConnection: close\r\n\r\nAuthorization was not accepted. Return to Daymark.";
#ifdef MSG_NOSIGNAL
        (void)send(client.get(), reply.data(), static_cast<int>(reply.size()), MSG_NOSIGNAL);
#else
        (void)send(client.get(), reply.data(), static_cast<int>(reply.size()), 0);
#endif
        if (declined) throw OAuthDenied();
        if (providerFailure) throw OAuthProviderError(*providerFailure);
        if (accepted) break;
    }
    if (code.empty() || impl_->cancelled.load()) throw std::runtime_error("Calendar authorization was cancelled or timed out");
    auto body = clientForm(impl_->config) + "&grant_type=authorization_code&code=" + formEncode(code)
        + "&redirect_uri=" + formEncode(impl_->redirect) + "&code_verifier=" + formEncode(impl_->verifier);
    auto reply = parseReply(impl_->post(impl_->config, body));
    auto tokens = std::make_unique<OAuthTokens::Impl>(); tokens->config = impl_->config; tokens->post = impl_->post;
    tokens->access = std::move(reply.access); tokens->refresh = std::move(reply.refresh);
    tokens->expires = std::chrono::steady_clock::now() + reply.lifetime;
    return std::shared_ptr<OAuthTokens>(new OAuthTokens(std::move(tokens)));
}
} // namespace daymark
