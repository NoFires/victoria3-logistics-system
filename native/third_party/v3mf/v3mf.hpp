/*
 * V3ModFramework (V3MF) - Modern C++20 Wrapper over the Stable C11 ABI
 *
 * SPDX-License-Identifier: MIT
 *
 * Header-only C++ convenience layer so mod authors writing C++ DLL mods get
 * clean RAII helpers, type-safe service lookup, and formatted logging while
 * keeping a 100% compiler-independent C ABI boundary across DLLs.
 */
#ifndef V3MF_HPP
#define V3MF_HPP

#include "v3mf.h"
#include <cstdarg>
#include <cstdio>
#include <string>
#include <string_view>

namespace v3mf {

class Context {
public:
    constexpr Context() noexcept = default;
    constexpr explicit Context(const V3MF_API *api, const char *tag) noexcept
        : api_(api), tag_(tag ? tag : "plugin") {}

    [[nodiscard]] constexpr bool valid() const noexcept {
        return api_ != nullptr && api_->struct_size >= sizeof(uint32_t) * 2;
    }

    [[nodiscard]] constexpr const V3MF_API *raw() const noexcept { return api_; }
    [[nodiscard]] constexpr const char *tag() const noexcept { return tag_; }

    [[nodiscard]] uintptr_t image_base() const noexcept {
        return V3MF_HAS(api_, image_base) ? api_->image_base() : 0;
    }
    [[nodiscard]] size_t image_size() const noexcept {
        return V3MF_HAS(api_, image_size) ? api_->image_size() : 0;
    }
    [[nodiscard]] std::string_view game_version() const noexcept {
        const char *s = V3MF_HAS(api_, game_version) ? api_->game_version() : "";
        return s ? s : "";
    }
    [[nodiscard]] std::string_view game_build_id() const noexcept {
        const char *s = V3MF_HAS(api_, game_build_id) ? api_->game_build_id() : "";
        return s ? s : "";
    }
    [[nodiscard]] std::string_view game_dir() const noexcept {
        const char *s = V3MF_HAS(api_, game_dir_utf8) ? api_->game_dir_utf8() : "";
        return s ? s : "";
    }
    [[nodiscard]] std::string_view framework_dir() const noexcept {
        const char *s = V3MF_HAS(api_, framework_dir_utf8) ? api_->framework_dir_utf8() : "";
        return s ? s : "";
    }
    [[nodiscard]] std::string_view user_dir() const noexcept {
        const char *s = V3MF_HAS(api_, user_dir_utf8) ? api_->user_dir_utf8() : "";
        return s ? s : "";
    }
    [[nodiscard]] std::string_view plugin_dir() const noexcept {
        const char *s = V3MF_HAS(api_, plugin_dir_utf8) ? api_->plugin_dir_utf8() : "";
        return s ? s : "";
    }

    void info(const char *fmt, ...) const noexcept V3MF_PRINTF(2, 3) {
        if (!V3MF_HAS(api_, log)) return;
        char buf[1536];
        va_list ap;
        va_start(ap, fmt);
        std::vsnprintf(buf, sizeof(buf), fmt, ap);
        va_end(ap);
        api_->log(V3MF_LOG_INFO, tag_, "%s", buf);
    }

    void warn(const char *fmt, ...) const noexcept V3MF_PRINTF(2, 3) {
        if (!V3MF_HAS(api_, log)) return;
        char buf[1536];
        va_list ap;
        va_start(ap, fmt);
        std::vsnprintf(buf, sizeof(buf), fmt, ap);
        va_end(ap);
        api_->log(V3MF_LOG_WARN, tag_, "%s", buf);
    }

    void error(const char *fmt, ...) const noexcept V3MF_PRINTF(2, 3) {
        if (!V3MF_HAS(api_, log)) return;
        char buf[1536];
        va_list ap;
        va_start(ap, fmt);
        std::vsnprintf(buf, sizeof(buf), fmt, ap);
        va_end(ap);
        api_->log(V3MF_LOG_ERROR, tag_, "%s", buf);
    }

    void print(const char *fmt, ...) const noexcept V3MF_PRINTF(2, 3) {
        if (!V3MF_HAS(api_, print)) return;
        char buf[2048];
        va_list ap;
        va_start(ap, fmt);
        std::vsnprintf(buf, sizeof(buf), fmt, ap);
        va_end(ap);
        api_->print("%s", buf);
    }

    [[nodiscard]] int hook_safe(void *target, v3mf_hook_fn pre, v3mf_hook_fn post, void *user = nullptr) const noexcept {
        return V3MF_HAS(api_, hook_safe) ? api_->hook_safe(target, pre, post, user) : V3MF_EFAIL;
    }

    [[nodiscard]] int unhook(void *target) const noexcept {
        return V3MF_HAS(api_, unhook) ? api_->unhook(target) : V3MF_EFAIL;
    }

    [[nodiscard]] int register_command(const char *name, const char *help, v3mf_command_fn fn, void *user = nullptr) const noexcept {
        return V3MF_HAS(api_, register_command) ? api_->register_command(name, help, fn, user) : V3MF_EFAIL;
    }

    [[nodiscard]] int on_frame(v3mf_frame_fn fn, void *user = nullptr) const noexcept {
        return V3MF_HAS(api_, on_frame) ? api_->on_frame(fn, user) : V3MF_EFAIL;
    }

    [[nodiscard]] int run_on_main(v3mf_frame_fn fn, void *user = nullptr) const noexcept {
        return V3MF_HAS(api_, run_on_main) ? api_->run_on_main(fn, user) : V3MF_EFAIL;
    }

    [[nodiscard]] int on_event(const char *name, v3mf_event_fn fn, void *user = nullptr) const noexcept {
        return V3MF_HAS(api_, on_event) ? api_->on_event(name, fn, user) : V3MF_EFAIL;
    }

    [[nodiscard]] int emit_event(const char *name, void *data = nullptr) const noexcept {
        return V3MF_HAS(api_, emit_event) ? api_->emit_event(name, data) : V3MF_EFAIL;
    }

    template <typename ServiceT>
    [[nodiscard]] const ServiceT *get_service(const char *service_name) const noexcept {
        if (!V3MF_HAS(api_, get_service)) return nullptr;
        return static_cast<const ServiceT *>(api_->get_service(service_name));
    }

    template <typename ServiceT>
    [[nodiscard]] int register_service(const char *service_name, const ServiceT *table) const noexcept {
        if (!V3MF_HAS(api_, register_service)) return V3MF_EFAIL;
        return api_->register_service(service_name, static_cast<const void *>(table));
    }

private:
    const V3MF_API *api_ = nullptr;
    const char     *tag_ = "plugin";
};

} // namespace v3mf

#endif /* V3MF_HPP */
