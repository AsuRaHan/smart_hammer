#pragma once

#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Core/Config.h"

namespace SHam::Approval {

class ApprovalManager {
public:
    static constexpr int kTimeout = 300;
    static constexpr std::size_t kMaxDecided = 512;
    using NotifyFn = std::function<void(const std::string& clientId,
                                        const std::string& chatId,
                                        const std::string& callId,
                                        const std::string& name,
                                        const std::string& arguments)>;

    static ApprovalManager& Get();

    void SetConfig(Core::Config* cfg) { m_config = cfg; }
    void SetNotifier(NotifyFn fn) { m_notify = std::move(fn); }

    bool IsApprovedForTool(const std::string& clientId,
                           const std::string& chatId,
                           const std::string& callId,
                           const std::string& name,
                           const std::string& arguments);

    void Decide(const std::string& chatId,
                const std::string& callId,
                bool approved,
                bool sessionApproved);

    void RequestStop(const std::string& chatId = "");

private:
    ApprovalManager() = default;
    static std::vector<std::string> DefaultRequireApproval();

    struct Pending {
        std::string name;
        std::string chatId;
        std::string callId;
        bool decided  = false;
        bool approved = false;
    };

    std::mutex m_mtx;
    std::condition_variable m_cv;
    std::unordered_map<std::string, Pending> m_pending; // key = callId
    std::unordered_set<std::string> m_session;          // key = chatId + "|" + name
    std::unordered_map<std::string, bool> m_decided;    // key = callId
    Core::Config* m_config = nullptr;
    NotifyFn m_notify;
};

} // namespace SHam::Approval
