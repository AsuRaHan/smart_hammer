#include "ApprovalManager.h"

#include <spdlog/spdlog.h>
#include <algorithm>
#include <chrono>

namespace SHam::Approval {

ApprovalManager& ApprovalManager::Get()
{
    static ApprovalManager instance;
    return instance;
}

std::vector<std::string> ApprovalManager::DefaultRequireApproval()
{
    return {"run_command", "ssh", "delete_file"};
}

bool ApprovalManager::IsApprovedForTool(const std::string& clientId,
                                        const std::string& chatId,
                                        const std::string& callId,
                                        const std::string& name,
                                        const std::string& arguments)
{
    auto need = DefaultRequireApproval();
    if (m_config) {
        try {
            need = m_config->Get<std::vector<std::string>>("tools.require_approval", need);
        } catch (...) {}
    }

    if (std::find(need.begin(), need.end(), name) == need.end()) {
        return true;
    }

    const std::string sessionKey = chatId + "|" + name;
    {
        std::lock_guard lock(m_mtx);
        if (m_session.count(sessionKey) > 0) {
            spdlog::info("[Approval] session-approved '{}' in chat={}", name, chatId);
            return true;
        }
        if (auto it = m_decided.find(callId); it != m_decided.end()) {
            return it->second;
        }
        m_pending[callId] = Pending{name, chatId, callId, false, false};
    }

    if (m_notify) {
        m_notify(clientId, chatId, callId, name, arguments);
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(kTimeout);
    std::unique_lock lk(m_mtx);
    while (true) {
        m_cv.wait_for(lk, std::chrono::seconds(1), [&] {
            auto it = m_pending.find(callId);
            return it == m_pending.end() || it->second.decided;
        });

        auto it = m_pending.find(callId);
        if (it == m_pending.end()) {
            return false;
        }
        if (!it->second.decided) {
            if (std::chrono::steady_clock::now() >= deadline) {
                spdlog::warn("[Approval] timeout for '{}' call={}", name, callId);
                m_pending.erase(it);
                if (m_decided.size() > ApprovalManager::kMaxDecided)
                    m_decided.erase(m_decided.begin());
                return false;
            }
            continue;
        }

        const bool ok = it->second.approved;
        m_pending.erase(it);
        if (m_decided.size() > ApprovalManager::kMaxDecided)
            m_decided.erase(m_decided.begin());
        m_decided[callId] = ok;
        spdlog::info("[Approval] '{}' call={} -> {}", name, callId, ok ? "allow" : "deny");
        return ok;
    }
}

void ApprovalManager::Decide(const std::string& chatId,
                             const std::string& callId,
                             bool approved,
                             bool sessionApproved)
{
    {
        std::lock_guard lock(m_mtx);
        auto it = m_pending.find(callId);
        if (it != m_pending.end()) {
            if (sessionApproved) {
                m_session.insert(it->second.chatId + "|" + it->second.name);
            }
            it->second.decided  = true;
            it->second.approved = approved || sessionApproved;
        }
        if (m_decided.size() > ApprovalManager::kMaxDecided)
            m_decided.erase(m_decided.begin());
        m_decided[callId] = approved || sessionApproved;
    }
    m_cv.notify_all();
}

void ApprovalManager::RequestStop(const std::string& chatId)
{
    {
        std::lock_guard lock(m_mtx);
        for (auto& [id, p] : m_pending) {
            if (chatId.empty() || p.chatId == chatId) {
                p.decided  = true;
                p.approved = false;
            }
        }
    }
    m_cv.notify_all();
}

} // namespace SHam::Approval
