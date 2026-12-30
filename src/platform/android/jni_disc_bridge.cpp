#include "platform/android/disc_import_abi.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <jni.h>
#include <string>
#include <vector>

namespace
{

struct CallbackCtx
{
    JNIEnv* env = nullptr;
    jobject progress = nullptr;
    jmethodID on_progress = nullptr;
    jmethodID is_cancelled = nullptr;
};

void OnNativeProgress(void* user_data, int track_index, int track_count, const char* track_name,
                      std::uint64_t bytes_done, std::uint64_t total_bytes)
{
    auto* ctx = static_cast<CallbackCtx*>(user_data);
    if (ctx == nullptr || ctx->env == nullptr || ctx->progress == nullptr ||
        ctx->on_progress == nullptr)
    {
        return;
    }
    jstring jname = ctx->env->NewStringUTF(track_name != nullptr ? track_name : "");
    ctx->env->CallVoidMethod(ctx->progress, ctx->on_progress, static_cast<jint>(track_index),
                             static_cast<jint>(track_count), jname, static_cast<jlong>(bytes_done),
                             static_cast<jlong>(total_bytes));
    if (jname != nullptr)
    {
        ctx->env->DeleteLocalRef(jname);
    }
    if (ctx->env->ExceptionCheck())
    {
        ctx->env->ExceptionClear();
    }
}

int IsNativeCancelled(void* user_data)
{
    auto* ctx = static_cast<CallbackCtx*>(user_data);
    if (ctx == nullptr || ctx->env == nullptr || ctx->progress == nullptr ||
        ctx->is_cancelled == nullptr)
    {
        return 0;
    }
    const jboolean cancelled = ctx->env->CallBooleanMethod(ctx->progress, ctx->is_cancelled);
    if (ctx->env->ExceptionCheck())
    {
        ctx->env->ExceptionClear();
        return 1;
    }
    return cancelled == JNI_TRUE ? 1 : 0;
}

std::string FromJString(JNIEnv* env, jstring value)
{
    if (value == nullptr)
    {
        return {};
    }
    const char* utf = env->GetStringUTFChars(value, nullptr);
    if (utf == nullptr)
    {
        return {};
    }
    std::string out(utf);
    env->ReleaseStringUTFChars(value, utf);
    return out;
}

jobject MakeStatusObject(JNIEnv* env, const bof3_android_disc_status& s)
{
    jclass cls = env->FindClass("org/bof3/port/NativeDisc$Status");
    if (cls == nullptr)
    {
        return nullptr;
    }
    jmethodID ctor = env->GetMethodID(
        cls, "<init>", "(ZZIIJJLjava/lang/String;Ljava/lang/String;Ljava/lang/String;)V");
    if (ctor == nullptr)
    {
        env->DeleteLocalRef(cls);
        return nullptr;
    }
    jstring jfmt = env->NewStringUTF(s.format_label);
    jstring jprimary = env->NewStringUTF(s.primary_name);
    jstring jsummary = env->NewStringUTF(s.summary);
    jobject obj = nullptr;
    if (jfmt != nullptr && jprimary != nullptr && jsummary != nullptr && !env->ExceptionCheck())
    {
        obj = env->NewObject(cls, ctor, s.installed != 0 ? JNI_TRUE : JNI_FALSE,
                             s.redump_exact != 0 ? JNI_TRUE : JNI_FALSE,
                             static_cast<jint>(s.present_tracks), static_cast<jint>(s.total_tracks),
                             static_cast<jlong>(s.installed_bytes),
                             static_cast<jlong>(s.expected_bytes), jfmt, jprimary, jsummary);
    }
    if (jfmt != nullptr)
    {
        env->DeleteLocalRef(jfmt);
    }
    if (jprimary != nullptr)
    {
        env->DeleteLocalRef(jprimary);
    }
    if (jsummary != nullptr)
    {
        env->DeleteLocalRef(jsummary);
    }
    env->DeleteLocalRef(cls);
    return obj;
}

void ThrowIoError(JNIEnv* env, const char* msg)
{
    jclass io_cls = env->FindClass("java/io/IOException");
    if (io_cls != nullptr)
    {
        env->ThrowNew(io_cls, msg != nullptr && msg[0] != '\0' ? msg : "Disc operation failed.");
        env->DeleteLocalRef(io_cls);
    }
}

bof3_android_disc_callbacks BindCallbacks(JNIEnv* env, jobject progress, CallbackCtx& ctx)
{
    ctx.env = env;
    ctx.progress = progress;
    if (progress != nullptr)
    {
        jclass cls = env->GetObjectClass(progress);
        if (cls != nullptr)
        {
            ctx.on_progress = env->GetMethodID(cls, "onProgress", "(IILjava/lang/String;JJ)V");
            if (env->ExceptionCheck())
            {
                env->ExceptionClear();
                ctx.on_progress = nullptr;
            }
            ctx.is_cancelled = env->GetMethodID(cls, "isCancelled", "()Z");
            if (env->ExceptionCheck())
            {
                env->ExceptionClear();
                ctx.is_cancelled = nullptr;
            }
            env->DeleteLocalRef(cls);
        }
    }
    return {.user_data = &ctx, .on_progress = OnNativeProgress, .is_cancelled = IsNativeCancelled};
}

} // namespace

extern "C"
{
    // NOLINTBEGIN(readability-identifier-naming)

    JNIEXPORT jobject JNICALL Java_org_bof3_port_NativeDisc_nativeInspect(JNIEnv* env, jclass,
                                                                          jstring files_dir)
    {
        const std::string dir = FromJString(env, files_dir);
        bof3_android_disc_status status{};
        if (bof3_android_disc_inspect(dir.c_str(), &status) != 0)
        {
            ThrowIoError(env, "Unable to inspect disc directory.");
            return nullptr;
        }
        return MakeStatusObject(env, status);
    }

    JNIEXPORT jobject JNICALL Java_org_bof3_port_NativeDisc_nativeVerify(JNIEnv* env, jclass,
                                                                         jstring files_dir,
                                                                         jobject progress)
    {
        const std::string dir = FromJString(env, files_dir);
        CallbackCtx ctx;
        const bof3_android_disc_callbacks cbs = BindCallbacks(env, progress, ctx);
        bof3_android_disc_status status{};
        std::array<char, 512> err{};
        if (bof3_android_disc_verify(dir.c_str(), &cbs, &status, err.data(), err.size()) != 0)
        {
            ThrowIoError(env, err.data());
            return nullptr;
        }
        return MakeStatusObject(env, status);
    }

    JNIEXPORT jstring JNICALL Java_org_bof3_port_NativeDisc_nativePrimaryPath(JNIEnv* env, jclass,
                                                                              jstring files_dir)
    {
        const std::string dir = FromJString(env, files_dir);
        std::array<char, 1024> path{};
        if (bof3_android_disc_primary_path(dir.c_str(), path.data(), path.size()) != 0)
        {
            return env->NewStringUTF("");
        }
        return env->NewStringUTF(path.data());
    }

    JNIEXPORT jobject JNICALL Java_org_bof3_port_NativeDisc_nativeImportFds(
        JNIEnv* env, jclass, jstring files_dir, jobjectArray names, jobjectArray parent_ids,
        jintArray depths, jintArray fds, jobject progress)
    {
        const std::string dir = FromJString(env, files_dir);
        const jsize count = names != nullptr ? env->GetArrayLength(names) : 0;
        if ((parent_ids != nullptr && env->GetArrayLength(parent_ids) != count) ||
            (depths != nullptr && env->GetArrayLength(depths) != count) ||
            (fds != nullptr && env->GetArrayLength(fds) != count))
        {
            ThrowIoError(env, "Mismatched disc import array lengths.");
            return nullptr;
        }
        std::vector<std::string> name_storage(static_cast<std::size_t>(count));
        std::vector<std::string> parent_storage(static_cast<std::size_t>(count));
        std::vector<bof3_android_fd_entry> entries(static_cast<std::size_t>(count));
        jint* depth_ptr = depths != nullptr ? env->GetIntArrayElements(depths, nullptr) : nullptr;
        jint* fd_ptr = fds != nullptr ? env->GetIntArrayElements(fds, nullptr) : nullptr;

        for (jsize i = 0; i < count; ++i)
        {
            const auto idx = static_cast<std::size_t>(i);
            auto jname = static_cast<jstring>(env->GetObjectArrayElement(names, i));
            auto jparent = parent_ids != nullptr
                               ? static_cast<jstring>(env->GetObjectArrayElement(parent_ids, i))
                               : nullptr;
            name_storage[idx] = FromJString(env, jname);
            parent_storage[idx] = FromJString(env, jparent);
            if (jname != nullptr)
            {
                env->DeleteLocalRef(jname);
            }
            if (jparent != nullptr)
            {
                env->DeleteLocalRef(jparent);
            }
            entries[idx] = {.name = name_storage[idx].c_str(),
                            .parent_id = parent_storage[idx].c_str(),
                            .depth = depth_ptr != nullptr ? static_cast<int>(depth_ptr[i]) : 0,
                            .fd = fd_ptr != nullptr ? static_cast<int>(fd_ptr[i]) : -1};
        }

        CallbackCtx ctx;
        const bof3_android_disc_callbacks cbs = BindCallbacks(env, progress, ctx);
        bof3_android_disc_status status{};
        std::array<char, 512> err{};
        const int rc = bof3_android_disc_import_fds(dir.c_str(), entries.data(), entries.size(),
                                                    &cbs, &status, err.data(), err.size());
        if (depth_ptr != nullptr)
        {
            env->ReleaseIntArrayElements(depths, depth_ptr, JNI_ABORT);
        }
        if (fd_ptr != nullptr)
        {
            env->ReleaseIntArrayElements(fds, fd_ptr, JNI_ABORT);
        }
        if (rc != 0)
        {
            ThrowIoError(env, err.data());
            return nullptr;
        }
        return MakeStatusObject(env, status);
    }

    JNIEXPORT void JNICALL Java_org_bof3_port_NativeDisc_nativeClear(JNIEnv* env, jclass,
                                                                     jstring files_dir)
    {
        const std::string dir = FromJString(env, files_dir);
        std::array<char, 256> err{};
        if (bof3_android_disc_clear(dir.c_str(), err.data(), err.size()) != 0)
        {
            ThrowIoError(env, err.data());
        }
    }

    JNIEXPORT jstring JNICALL Java_org_bof3_port_NativeDisc_nativeSanitizeRenderer(JNIEnv* env,
                                                                                   jclass,
                                                                                   jstring raw_mode)
    {
        const std::string mode = FromJString(env, raw_mode);
        return env->NewStringUTF(bof3_android_disc_sanitize_renderer(mode.c_str()));
    }

    JNIEXPORT jstring JNICALL
    Java_org_bof3_port_NativeDisc_nativeDefaultRenderer(JNIEnv* env, jclass, jboolean has_vulkan)
    {
        return env->NewStringUTF(
            bof3_android_disc_default_renderer(has_vulkan == JNI_TRUE ? 1 : 0));
    }

    // NOLINTEND(readability-identifier-naming)

} // extern "C"
