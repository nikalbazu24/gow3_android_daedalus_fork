/* C interface of the GPU library (gpu/): shadPS4's Liverpool/Vulkan video core,
 * GnmDriver, VideoOut and kernel event queues, adapted to the native loader. */
#ifndef GOW3GPU_H
#define GOW3GPU_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    const char *title;          /* window title */
    const char *serial;         /* CUSA id, names the pipeline cache */
    const char *user_dir;       /* pipeline cache/logs directory */
    uint32_t sdk_version;       /* from the eboot's procparam */
    uint32_t psf_attributes;    /* param.sfo ATTRIBUTE */
    int32_t width, height;      /* initial window size */
} Gow3GpuConfig;
/* Registers kernel event queues (needed with or without graphics). */
void gow3gpu_register_kernel(void);
/* Creates window, Vulkan device, presenter and GPU command processor. */
int gow3gpu_init(const Gow3GpuConfig *config);
/* Runs the renderer phase of a checkpoint with the command and presentation
 * workers stopped at a completed frame. Call after parking the guest and any
 * external renderer producers, with no GPU/VideoOut locks held. The timeout
 * covers admission. After admission, the callback finishes before return.
 * Returns -1 if unavailable or busy, otherwise the capture callback's result.
 */
int gow3gpu_capture_at_checkpoint(int (*capture)(void*), void* context,
                                  uint32_t admission_timeout_ms);
typedef struct {
    uintptr_t address;
    size_t size;
} ThorGuestWriteRange;
typedef int (*ThorCheckpointBufferSink)(void *context, const ThorGuestWriteRange *ranges,
                                        size_t count, const void *bytes, size_t byte_count);
/* Same pause contract as gow3gpu_capture_at_checkpoint. The callback receives
 * packed bytes for pending writes held by guest-backed Vulkan buffer arenas.
 * Consume the byte view during the call. A Vulkan failure during submission
 * or completion returns -2 and requires rebuilding the renderer session.
 */
int gow3gpu_capture_checkpoint_buffers(ThorCheckpointBufferSink capture, void *context,
                                       uint32_t admission_timeout_ms, uint64_t byte_budget);
/* Function for an imported NID ("NID#lib#mod"), or 0 when the GPU library does not provide it. */
uintptr_t gow3gpu_resolve(const char *scoped_nid);
/* Called first by the loader's SIGSEGV handler: 1 when a GPU page-tracking fault was handled. */
int gow3gpu_handle_fault(void *ucontext, void *address);
/* GOW3_WRITE_LOG=1: prints the logged GPU-side writes to guest memory near the fault. */
void gow3gpu_dump_guest_writes(void *ucontext);
/* Keyboard text entry through the game window (IME dialog). begin returns 0 when
 * no window exists; poll returns 0 typing, 1 confirmed, 2 cancelled (UTF-8 text). */
int gow3gpu_text_input_begin(const char *initial_utf8, const char *prompt_utf8);
int gow3gpu_text_input_poll(char *out_utf8, uint64_t size);
/* A list for the player to choose from, drawn over the game (save list). images: a PNG path per
 * item drawn beside it (NULL array or entry: none). begin: 0 when no window exists.
 * poll: -1 while open, -2 cancelled, else the chosen index. */
int gow3gpu_choice_begin(const char *title, const char *const *items, const char *const *images, int count, int focus);
int gow3gpu_choice_poll(void);
void gow3gpu_choice_cancel(void);
/* runtime_pad.c 发布的 pad 快照(游戏线程写),由 overlay 的对话框在各自的线程上读。
 * Android 的屏幕手柄只写 pad 状态文件,那会变成 PadData,不会产生任何 SDL 事件 —— 存档列表
 * 否则永远看不到它。`buttons` 是注入的 PS4 按键掩码(布局与 runtime_pad.c 自己的枚举一致)。
 * 只有这一个方向:对话框在 overlay 内部读它,所以这里不需要 getter。 */
void gow3gpu_pad_publish(uint32_t buttons);
/* 1 while the in-game settings menu is open: the game's pad input is held neutral. */
int gow3gpu_overlay_captures_input(void);
/* Number of symbols registered by the vendored libraries (diagnostics). */
unsigned gow3gpu_symbol_count(void);
#ifdef __cplusplus
}
#endif
#endif
