#pragma once

#include <winsock2.h>
#include <windows.h>
#include <atomic>
#include <mutex>
#include <string>
#include <thread>

class WebAccountBridge {
public:
    struct Status {
        std::string email;
        std::wstring avatarPath;
        std::string message;
        bool connected = false;
        bool waiting = false;
    };
    enum class PublishStatus { Idle, Publishing, Published, SignInRequired, LimitReached, InvalidProfile, Failed };

    ~WebAccountBridge();
    bool StartLogin(HWND owner, bool registerMode = false);
    void Disconnect();
    Status GetStatus() const;
    void RestoreIfNeeded();
    void PublishProfile(std::string json);
    PublishStatus GetPublishStatus() const;
    void OpenProfileLibrary(HWND owner, bool manageProfiles = false);
    bool IsOpeningProfileLibrary() const;

private:
    void Stop();
    void Serve(unsigned short port, std::string state);

    mutable std::mutex mutex_;
    std::thread worker_;
    std::thread publishWorker_;
    std::atomic<PublishStatus> publishStatus_{PublishStatus::Idle};
    std::thread libraryWorker_;
    std::atomic<bool> libraryOpening_{false};
    std::atomic<SOCKET> listener_{INVALID_SOCKET};
    std::string email_;
    std::wstring avatarPath_;
    std::string message_;
    unsigned long long expiresAt_ = 0;
    bool waiting_ = false;
    unsigned long long nextRestore_ = 0;
    unsigned long long nextActivity_ = 0;
    std::string idToken_;
    std::string uid_;
    bool activityLoginPending_ = false;
};
