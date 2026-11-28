#pragma once

#include "d3d12_srv_source.h"

#include <atomic>
#include <list>
#include <memory>
#include <mutex>

namespace temp_recomp {

// One ownership token covers image validation and lazy CPU descriptor storage.
// The renderer owns all descriptor sources. The last image owner can post
// retirement on a different thread.
class D3D12SrvAttachments {
    struct Node;
    using Nodes = std::list<Node>;

    struct Node {
        D3D12SrvSource source;
        Nodes::iterator entry;
        Node* next = nullptr;
    };

    struct Mailbox {
        explicit Mailbox(void* owner) : device_owner(owner) {}

        std::mutex mutex;
        std::atomic<void*> device_owner;
        std::atomic<bool> pending{false};
        Node* retired = nullptr;
        bool open = true;
        Nodes nodes;
    };

public:
    class Attachment {
        friend class D3D12SrvAttachments;
        std::weak_ptr<Mailbox> mailbox_;
        Node* node_ = nullptr;

    public:
        Attachment() = default;
        Attachment(const Attachment&) = delete;
        Attachment& operator=(const Attachment&) = delete;

        // Use the returned owner only on its serialized renderer thread.
        void* DeviceOwner() const noexcept {
            const auto owner = mailbox_.lock();
            return owner ? owner->device_owner.load(std::memory_order_acquire) : nullptr;
        }

        ~Attachment() {
            if (!node_) return;
            if (auto mailbox = mailbox_.lock()) {
                std::lock_guard lock(mailbox->mutex);
                if (!mailbox->open) return;
                node_->next = mailbox->retired;
                mailbox->retired = node_;
                mailbox->pending.store(true, std::memory_order_release);
            }
        }
    };

    explicit D3D12SrvAttachments(void* owner = nullptr) : device_owner_(owner) {}
    D3D12SrvAttachments(const D3D12SrvAttachments&) = delete;
    D3D12SrvAttachments& operator=(const D3D12SrvAttachments&) = delete;
    ~D3D12SrvAttachments() { Clear(); }

    size_t size() const noexcept { return mailbox_ ? mailbox_->nodes.size() : 0; }

    bool Owns(const Attachment& image) const noexcept {
        return mailbox_ && !image.mailbox_.owner_before(mailbox_) && !mailbox_.owner_before(image.mailbox_);
    }

    void Bind(Attachment& image) {
        if (Owns(image)) return;
        const std::weak_ptr<Mailbox> empty;
        if (image.mailbox_.owner_before(empty) || empty.owner_before(image.mailbox_))
            throw std::logic_error("CPU SRV attachment belongs to a different renderer");
        if (!mailbox_) mailbox_ = std::make_shared<Mailbox>(device_owner_);
        image.mailbox_ = mailbox_;
    }

    D3D12SrvSource& Get(Attachment& image) {
        Bind(image);
        if (!image.node_) {
            auto& nodes = mailbox_->nodes;
            const auto entry = nodes.emplace(nodes.begin());
            entry->entry = entry;
            image.node_ = &*entry;
        }
        return image.node_->source;
    }

    void Reap() {
        if (!mailbox_ || !mailbox_->pending.load(std::memory_order_acquire)) return;
        Node* retired;
        {
            std::lock_guard lock(mailbox_->mutex);
            retired = std::exchange(mailbox_->retired, nullptr);
            mailbox_->pending.store(false, std::memory_order_relaxed);
        }
        while (retired) {
            Node* next = retired->next;
            mailbox_->nodes.erase(retired->entry);
            retired = next;
        }
    }

    // Live images may outlast the renderer. Close the token before returning
    // the descriptor slots, while the pool is still alive.
    void Clear() {
        if (mailbox_) {
            auto mailbox = std::move(mailbox_);
            {
                std::lock_guard lock(mailbox->mutex);
                mailbox->open = false;
                mailbox->device_owner.store(nullptr, std::memory_order_release);
            }
            mailbox->nodes.clear();
        }
    }

private:
    void* const device_owner_;
    std::shared_ptr<Mailbox> mailbox_;
};

} // namespace temp_recomp
