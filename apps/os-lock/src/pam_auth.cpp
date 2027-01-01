#include "pam_auth.hpp"

#include <pwd.h>
#include <security/pam_appl.h>
#include <signal.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <sstream>
#include <system_error>
#include <utility>
#include <vector>

namespace os_lock {
namespace {

std::string currentUser() {
    passwd entry{};
    passwd *found = nullptr;
    std::vector<char> buffer(16384);
    getpwuid_r(getuid(), &entry, buffer.data(), buffer.size(), &found);
    return found ? found->pw_name : "";
}

std::string configurationOf(const std::string &service, const std::string &directory) {
    const auto directories =
        directory.empty() ? std::vector<std::string>{"/etc/pam.d", "/usr/lib/pam.d"} : std::vector{directory};
    for (const auto &candidate : directories) {
        std::error_code error;
        const std::string path = candidate + "/" + service;
        if (std::filesystem::is_regular_file(path, error)) return path;
    }
    return {};
}

bool hasAccountRules(const std::string &path) {
    std::ifstream file(path);
    for (std::string line; std::getline(file, line);) {
        std::string type;
        std::istringstream(line) >> type;
        // "-account" ignores a module that is not installed
        if (type == "account" || type == "-account" || type == "@include") return true;
    }
    return false;
}

struct Conversation {
    const Secret *password;
    const std::string *user;
    std::string messages;
};

void discard(pam_response *replies, int count) {
    for (int index = 0; index < count; ++index) {
        if (char *text = replies[index].resp) {
            explicit_bzero(text, std::strlen(text));
            std::free(text);
        }
    }
    std::free(replies);
}

// libpam frees the replies, and its modules overwrite them first.
int converse(int count, const pam_message **messages, pam_response **replies, void *data) {
    auto &conversation = *static_cast<Conversation *>(data);
    if (count <= 0 || count > PAM_MAX_NUM_MSG) return PAM_CONV_ERR;
    auto *answers = static_cast<pam_response *>(std::calloc(size_t(count), sizeof(pam_response)));
    if (!answers) return PAM_BUF_ERR;
    for (int index = 0; index < count; ++index) {
        const pam_message &message = *messages[index];
        const char *answer = nullptr;
        switch (message.msg_style) {
        case PAM_PROMPT_ECHO_OFF: answer = conversation.password->c_str(); break;
        case PAM_PROMPT_ECHO_ON: answer = conversation.user->c_str(); break;
        case PAM_ERROR_MSG:
        case PAM_TEXT_INFO:
            if (message.msg && *message.msg) {
                conversation.messages += (conversation.messages.empty() ? "" : " ") + std::string(message.msg);
            }
            continue;
        default: discard(answers, count); return PAM_CONV_ERR;
        }
        answers[index].resp = strdup(answer);
        if (!answers[index].resp) {
            discard(answers, count);
            return PAM_BUF_ERR;
        }
    }
    *replies = answers;
    return PAM_SUCCESS;
}

class Transaction {
public:
    Transaction(const std::string &service, const std::string &user, const std::string &directory, Conversation &data)
        : conversation_{converse, &data} {
        status = directory.empty()
            ? pam_start(service.c_str(), user.c_str(), &conversation_, &handle_)
            : pam_start_confdir(service.c_str(), user.c_str(), &conversation_, directory.c_str(), &handle_);
    }
    ~Transaction() {
        if (handle_) pam_end(handle_, status);
    }
    Transaction(const Transaction &) = delete;
    Transaction &operator=(const Transaction &) = delete;

    bool authenticate() { return status == PAM_SUCCESS && (status = ::pam_authenticate(handle_, 0)) == PAM_SUCCESS; }
    bool checkAccount() {
        if (status == PAM_SUCCESS) status = ::pam_acct_mgmt(handle_, 0);
        // It wants a new password at the next login. The current one was right all the same.
        if (status == PAM_NEW_AUTHTOK_REQD) status = PAM_SUCCESS;
        return status == PAM_SUCCESS;
    }

    int status = PAM_SYSTEM_ERR;

private:
    pam_conv conversation_;
    pam_handle_t *handle_ = nullptr;
};

AuthResult resultOf(int status, std::string messages) {
    using Outcome = AuthResult::Outcome;
    switch (status) {
    case PAM_SUCCESS: return {Outcome::Success, {}};
    case PAM_AUTH_ERR:
    case PAM_USER_UNKNOWN:
    case PAM_MAXTRIES:
    case PAM_PERM_DENIED:
    case PAM_ACCT_EXPIRED: return {Outcome::Denied, std::move(messages)};
    default: return {Outcome::Unavailable, messages.empty() ? pam_strerror(nullptr, status) : std::move(messages)};
    }
}

} // namespace

PamAuthBackend::PamAuthBackend() : PamAuthBackend(Options()) {}

PamAuthBackend::PamAuthBackend(Options options) : options_(std::move(options)) {
    if (options_.user.empty()) options_.user = currentUser();
    // pam_start does not say that a service is unknown: it takes "other", which denies everyone.
    const auto &directory = options_.configDirectory;
    const auto own = configurationOf(options_.service, directory);
    service_ = own.empty() ? options_.fallbackService : options_.service;
    // Hyprlock's own file has only an auth line.
    accountService_ = !own.empty() && hasAccountRules(own) ? service_ : options_.fallbackService;
    hasFaceService_ = !configurationOf(options_.faceService, directory).empty();
}

AuthResult PamAuthBackend::authenticate(Secret password) {
    if (options_.user.empty()) return {AuthResult::Outcome::Unavailable, "no user"};
    Conversation conversation{&password, &options_.user, {}};
    Transaction login(service_, options_.user, options_.configDirectory, conversation);
    const bool authenticated = login.authenticate();
    password.clear();
    if (!authenticated) return resultOf(login.status, std::move(conversation.messages));

    conversation.messages.clear();
    if (accountService_ == service_) {
        login.checkAccount();
        return resultOf(login.status, std::move(conversation.messages));
    }
    Transaction account(accountService_, options_.user, options_.configDirectory, conversation);
    account.checkAccount();
    return resultOf(account.status, std::move(conversation.messages));
}

AuthResult PamAuthBackend::authenticateBiometric() {
    if (options_.user.empty()) return {AuthResult::Outcome::Unavailable, "no user"};
    Secret empty;
    Conversation conversation{&empty, &options_.user, {}};
    if (hasFaceService_) {
        Transaction policy(options_.faceService, options_.user, options_.configDirectory, conversation);
        if (!policy.authenticate()) return resultOf(policy.status, std::move(conversation.messages));
        conversation.messages.clear();
    }
    Transaction account(accountService_, options_.user, options_.configDirectory, conversation);
    account.checkAccount();
    return resultOf(account.status, std::move(conversation.messages));
}

AuthResult MockAuthBackend::authenticate(Secret password) {
    const bool right = ++attempts_ > options_.failures && password.view() == options_.password;
    password.clear();
    std::this_thread::sleep_for(options_.delay);
    if (right) return {AuthResult::Outcome::Success, {}};
    return {AuthResult::Outcome::Denied, options_.deniedMessage};
}

AuthResult MockAuthBackend::authenticateBiometric() {
    std::this_thread::sleep_for(options_.delay);
    return {AuthResult::Outcome::Success, {}};
}

// ---- Worker ----

struct PamAuthenticator::Shared {
    explicit Shared(std::unique_ptr<AuthBackend> checker)
        : backend(std::move(checker)), wake(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)) {
        if (wake < 0) throw std::system_error(errno, std::generic_category(), "eventfd");
    }
    ~Shared() { close(wake); }
    // With the mutex held
    void tell(AuthResult answer) {
        result = std::move(answer);
        const uint64_t one = 1;
        [[maybe_unused]] const auto written = write(wake, &one, sizeof(one));
    }

    std::unique_ptr<AuthBackend> backend;
    int wake;
    std::mutex mutex;
    std::condition_variable changed;
    std::optional<Secret> request;
    bool biometricRequest = false;
    std::optional<AuthResult> result;
    bool stopping = false;
};

PamAuthenticator::PamAuthenticator(uiui::wayland::EventLoop &loop, std::unique_ptr<AuthBackend> backend)
    : shared_(std::make_shared<Shared>(std::move(backend))),
      watch_(loop.watch(shared_->wake, EPOLLIN, [this](uint32_t) { finish(); })) {}

PamAuthenticator::~PamAuthenticator() {
    watch_.reset();
    if (!worker_.joinable()) return;
    {
        const std::lock_guard lock(shared_->mutex);
        shared_->stopping = true;
        shared_->request.reset();
        shared_->biometricRequest = false;
    }
    shared_->changed.notify_one();
    // A worker inside PAM keeps what it needs alive by itself.
    if (busy_) worker_.detach();
    else worker_.join();
}

bool PamAuthenticator::authenticate(Secret password, Completion done) {
    return ask(std::move(password), std::move(done));
}

bool PamAuthenticator::authenticateBiometric(Completion done) {
    return ask(std::nullopt, std::move(done));
}

bool PamAuthenticator::ask(std::optional<Secret> password, Completion done) {
    if (busy_) return false;
    busy_ = true;
    done_ = std::move(done);
    {
        const std::lock_guard lock(shared_->mutex);
        shared_->biometricRequest = !password;
        shared_->request = std::move(password);
    }
    if (worker_.joinable()) {
        shared_->changed.notify_one();
        return true;
    }
    // Signals belong to the main thread
    sigset_t all, before;
    sigfillset(&all);
    pthread_sigmask(SIG_SETMASK, &all, &before);
    try {
        worker_ = std::thread([shared = shared_] { work(shared); });
    } catch (const std::system_error &error) {
        // No thread to be had right now. The next attempt may get one, so that is the answer, and not the end of the lock.
        const std::lock_guard lock(shared_->mutex);
        shared_->request.reset();
        shared_->biometricRequest = false;
        shared_->tell({AuthResult::Outcome::Unavailable, error.what()});
    }
    pthread_sigmask(SIG_SETMASK, &before, nullptr);
    return true;
}

void PamAuthenticator::work(const std::shared_ptr<Shared> &shared) {
    std::unique_lock lock(shared->mutex);
    while (true) {
        shared->changed.wait(lock, [&] { return shared->stopping || shared->request || shared->biometricRequest; });
        if (shared->stopping) return;
        const bool biometric = std::exchange(shared->biometricRequest, false);
        std::optional<Secret> password;
        if (!biometric) {
            password = std::move(*shared->request);
            shared->request.reset();
        }
        lock.unlock();
        AuthResult result;
        try {
            result = biometric ? shared->backend->authenticateBiometric()
                               : shared->backend->authenticate(std::move(*password));
        } catch (const std::exception &error) {
            result = {AuthResult::Outcome::Unavailable, error.what()};
        }
        lock.lock();
        shared->tell(std::move(result));
    }
}

void PamAuthenticator::finish() {
    uint64_t count = 0;
    [[maybe_unused]] const auto size = read(shared_->wake, &count, sizeof(count));
    std::optional<AuthResult> result;
    {
        const std::lock_guard lock(shared_->mutex);
        result = std::exchange(shared_->result, std::nullopt);
    }
    if (!result) return;
    busy_ = false;
    if (const auto done = std::exchange(done_, nullptr)) done(*result);
}

} // namespace os_lock
