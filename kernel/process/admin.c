#include "../include/admin.h"
#include "../include/admin_api.h"
#include "../include/clock.h"
#include "../include/file_ops.h"
#include "../include/graphics.h"
#include "../include/io.h"
#include "../include/kernos8x16.h"
#include "../include/keyboard.h"
#include "../include/password.h"
#include "../include/power.h"
#include "../include/process.h"
#include "../include/serial.h"
#include "../include/status.h"
#include "../include/storage.h"
#include "../include/string.h"
#include "../include/timer.h"
#include "surface.h"
#include <cpuid.h>

#define PASSWORD_MIN 8
#define PASSWORD_MAX 96
#define PASSWORD_ROUNDS 600000U
#define APPROVAL_MS 30000
#define RETRY_MS 3000
#define ADMIN_DIRECTORY "X:/config/system/admin"
#define ADMIN_VERIFIER ADMIN_DIRECTORY "/VERIFY.BIN"

typedef struct
{
    uint8_t marker[8], salt[16],
        digest[PASSWORD_DIGEST_SIZE];
} verifier_t;

static const uint8_t marker[8] = {
    'K', 'A', 'D', 'M', 1, 1, 0, 0};

static struct
{
    uint64_t requester, id, target, deadline,
        root_generation;
    unsigned action;
} pending;

static uint64_t next_id = 1, retry_at;
static int attention, f12_held, capturing;
static uint8_t *secret;
static unsigned length;
static int response;

static void audit (
    const char *message, uint64_t id
)
{
    serial_write_string("[ ADMIN ] ");
    serial_write_string(message);
    if (id)
    {
        serial_write_string(" request ");
        serial_write_hex64(id);
    }
    serial_write_char('\n');
}

static int load_verifier (
    verifier_t *record
)
{
    vfs_admin_access(1);
    int fd = vfs_open(ADMIN_VERIFIER, VFS_READ);
    int status = fd;
    if (fd >= 0)
    {
        int64_t size =
            vfs_read(fd, record, sizeof(*record));
        uint8_t extra;
        int64_t tail = size == sizeof(*record)
                           ? vfs_read(fd, &extra, 1)
                           : K_CORRUPT;
        vfs_close(fd);
        status = size < 0   ? size
                 : tail < 0 ? tail
                            : K_CORRUPT;
        if (tail == 0 && password_equal(record->marker,
                                        marker,
                                        sizeof(marker)))
        {
            status = 0;
        }
    }
    vfs_admin_access(0);
    return status;
}

static int ensure_directory (
    const char *path
)
{
    fs_info_t info;
    int status = vfs_stat(path, &info);
    if (status == K_NOENT)
    {
        return vfs_create(path, FS_DIRECTORY);
    }
    return status                      ? status
           : info.type == FS_DIRECTORY ? 0
                                       : K_NOTDIR;
}

static int save_verifier (
    const verifier_t *record, int rotate
)
{
    static const char *const directories[] = {
        "X:/config", "X:/config/system", ADMIN_DIRECTORY};
    vfs_admin_access(1);
    int status = 0;
    for (unsigned i = 0;
         !status &&
         i < sizeof(directories) / sizeof(*directories);
         i++)
    {
        status = ensure_directory(directories[i]);
    }
    if (!status)
    {
        file_stage_t stage = {0};
        file_issue_t issue = {0};
        status = file_stage_begin(
            &stage, ADMIN_VERIFIER, rotate, 0
        );
        if (!status)
        {
            stage.record_recovery = 1;
            int64_t written = file_stage_append(
                &stage, record, sizeof(*record)
            );
            if (written < 0)
            {
                file_stage_abort(&stage, &issue);
                status = written;
            }
            else
            {
                status = file_stage_commit(&stage, &issue);
                if (!status && issue.path[0])
                {
                    status = K_IO;
                }
            }
        }
    }
    vfs_admin_access(0);
    return status;
}

static int fill_salt (
    uint8_t salt[16]
)
{
    unsigned eax, ebx, ecx, edx;
    if (!__get_cpuid(1, &eax, &ebx, &ecx, &edx) ||
        !(ecx & bit_RDRND))
    {
        return K_UNSUPPORTED;
    }
    for (unsigned i = 0; i < 16; i += sizeof(uint64_t))
    {
        uint64_t word;
        unsigned char valid = 0;
        for (unsigned n = 0; n < 16 && !valid; n++)
        {
            __asm__ volatile("rdrand %0; setc %1"
                             : "=r"(word),
                               "=qm"(valid)::"cc");
        }
        if (!valid)
        {
            return K_UNSUPPORTED;
        }
        memcpy(salt + i, &word, sizeof(word));
    }
    return 0;
}

static void draw_text (
    unsigned y, const char *text, uint32_t colour
)
{
    for (unsigned x = 24;
         *text && x + 8 <= graphics_width();
         text++, x += 8)
    {
        graphics_blit_mono(x,
                           y,
                           kernos_font8x16[(uint8_t)*text],
                           8,
                           16,
                           colour,
                           0x101A2C);
    }
}

static void draw_number (
    unsigned y, const char *label, uint64_t value
)
{
    char line[48];
    size_t start = strlen(label);
    memcpy(line, label, start);
    for (unsigned n = 0; n < 16; n++)
    {
        line[start + n] =
            "0123456789ABCDEF"[(value >> (60 - n * 4)) &
                               15];
    }
    line[start + 16] = 0;
    draw_text(y, line, 0xE9F1EF);
}

static int read_secret (
    uint8_t buffer[PASSWORD_MAX],
    const char *prompt,
    uint64_t deadline
)
{
    if (!graphics_mode() || !clock_ms())
    {
        return K_UNSUPPORTED;
    }
    uint32_t root;
    if (vfs_volume("X:/", &root))
    {
        return K_PATH;
    }
    uint64_t root_generation = vfs_root_generation();
    graphics_fill(0x101A2C);
    draw_text(24, "Kernos administrator console", 0xA6DFDF);
    if (pending.id && attention)
    {
        const char *action =
            pending.action == ADMIN_TERMINATE
                ? "Terminate process"
            : pending.action == ADMIN_REBOOT
                ? "Restart Kernos"
                : "Shut down Kernos";
        draw_text(56, action, 0xE9F1EF);
        draw_number(80,
                    "Requester PID 0x",
                    pending.requester);
        draw_text(100,
                  process_admin_name(pending.requester),
                  0xA6DFDF);
        if (pending.target)
        {
            draw_number(124,
                        "Target PID    0x",
                        pending.target);
            draw_text(144,
                      process_admin_name(pending.target),
                      0xA6DFDF);
        }
    }
    draw_text(184, prompt, 0xE9F1EF);
    draw_text(
        216,
        "Password input is hidden. [Enter] to submit. "
        "[Esc] to cancel.",
        0xA6DFDF
    );
    graphics_present();

    secret = buffer;
    length = 0;
    response = K_AGAIN;
    capturing = 1;
    while (response == K_AGAIN)
    {
        if (clock_ms() >= deadline)
        {
            response = K_CANCELLED;
            break;
        }
        storage_poll();
        if (root_generation != vfs_root_generation())
        {
            response = K_CANCELLED;
            break;
        }
        uint64_t tick = timer_ticks;
        keyboard_poll_sources();
        keyboard_process();
        uint64_t flags = interrupts_save();
        if (response == K_AGAIN && timer_preemptive() &&
            tick == timer_ticks && !keyboard_pending())
        {
            __asm__ volatile("sti; hlt" ::: "memory");
        }
        interrupts_restore(flags);
    }
    secret = 0;
    return response;
}

int admin_capturing (
    void
)
{
    return capturing || attention;
}

int admin_attention_key (
    unsigned code, unsigned modifiers, unsigned flags
)
{
    if (code != 0x58)
    {
        return 0;
    }
    if (f12_held)
    {
        f12_held = !!(flags & INPUT_PRESS);
        return 1;
    }
    if ((flags & INPUT_PRESS) && !(flags & INPUT_REPEAT) &&
        (modifiers & (INPUT_CTRL | INPUT_ALT)) ==
            (INPUT_CTRL | INPUT_ALT))
    {
        f12_held = 1;
        if (pending.id && !capturing)
        {
            attention = 1;
        }
        return 1;
    }
    return 0;
}

void admin_reset_input (
    void
)
{
    f12_held = 0;
    if (secret && response == K_AGAIN)
    {
        response = K_CANCELLED;
    }
}

int admin_capture_key (
    unsigned key
)
{
    if (!capturing)
    {
        return attention;
    }
    if (!secret || response != K_AGAIN)
    {
        return 1;
    }
    if (key == 27)
    {
        response = K_CANCELLED;
    }
    else if (key == '\n')
    {
        response = length;
    }
    else if (key == '\b' && length)
    {
        secret[--length] = 0;
    }
    else if (key >= 32 && key < 127)
    {
        if (length == PASSWORD_MAX)
        {
            response = K_RANGE;
        }
        else
        {
            secret[length++] = key;
        }
    }
    return 1;
}

static int authenticate (
    const verifier_t *record, uint64_t deadline
)
{
    uint8_t input[PASSWORD_MAX],
        digest[PASSWORD_DIGEST_SIZE];
    int status = read_secret(
        input, "Enter the administrator password.", deadline
    );
    if (status >= 0)
    {
        password_derive(input,
                        status,
                        record->salt,
                        sizeof(record->salt),
                        PASSWORD_ROUNDS,
                        digest);
        status = password_equal(digest,
                                record->digest,
                                sizeof(digest))
                     ? 0
                     : K_DENIED;
        if (status == K_DENIED)
        {
            retry_at = clock_ms() + RETRY_MS;
        }
    }
    password_clear(input, sizeof(input));
    password_clear(digest, sizeof(digest));
    return status;
}

static void leave_prompt (
    void
)
{
    capturing = 0;
    attention = 0;
    process_admin_reset_input();
    surface_restore_output();
}

int admin_configure (
    int rotate
)
{
    fs_info_t root;
    int status = vfs_stat("X:/", &root);
    if (status < 0 || root.readonly)
    {
        return status < 0 ? status : K_READONLY;
    }
    uint64_t root_generation = vfs_root_generation();
    verifier_t record = {0};
    status = load_verifier(&record);
    if (rotate)
    {
        if (status < 0 || clock_ms() < retry_at)
        {
            password_clear(&record, sizeof(record));
            return status < 0 ? status : K_AGAIN;
        }
        status =
            authenticate(&record, clock_ms() + APPROVAL_MS);
    }
    else if (status != K_NOENT)
    {
        password_clear(&record, sizeof(record));
        return status == 0 ? K_EXISTS : status;
    }
    else
    {
        // An interrupted provision or rotation requires
        // offline recovery before changing the verifier.
        vfs_admin_access(1);
        uint64_t cookie = 0;
        fs_info_t entry;
        int found =
            vfs_readdir(ADMIN_DIRECTORY, &cookie, &entry);
        vfs_admin_access(0);
        status = found == K_NOENT || !found ? 0
                 : found > 0                ? K_CORRUPT
                                            : found;
    }

    uint8_t input[PASSWORD_MAX], confirm[PASSWORD_MAX];
    if (!status)
    {
        memcpy(record.marker, marker, sizeof(marker));
        status = fill_salt(record.salt);
    }
    if (!status)
    {
        int size = read_secret(input,
                               "New administrator password "
                               "(8 to 96 characters).",
                               clock_ms() + APPROVAL_MS);
        status = size < 0              ? size
                 : size < PASSWORD_MIN ? K_RANGE
                                       : 0;
        if (!status)
        {
            int repeated = read_secret(
                confirm,
                "Repeat the new administrator password.",
                clock_ms() + APPROVAL_MS
            );
            if (repeated != size ||
                !password_equal(input, confirm, size))
            {
                status =
                    repeated < 0 ? repeated : K_INVALID;
            }
        }
        if (!status)
        {
            password_derive(input,
                            size,
                            record.salt,
                            sizeof(record.salt),
                            PASSWORD_ROUNDS,
                            record.digest);
            storage_poll();
            status =
                root_generation == vfs_root_generation()
                    ? save_verifier(&record, rotate)
                    : K_CANCELLED;
        }
    }
    password_clear(input, sizeof(input));
    password_clear(confirm, sizeof(confirm));
    password_clear(&record, sizeof(record));
    if (capturing)
    {
        leave_prompt();
    }
    if (!status)
    {
        audit(rotate ? "Password rotated"
                     : "Password configured",
              0);
    }
    return status;
}

static void finish_request (
    int result
)
{
    audit(result == 0             ? "Approved"
          : result == K_DENIED    ? "Denied"
          : result == K_CANCELLED ? "Cancelled"
                                  : "Failed",
          pending.id);
    process_admin_complete(pending.requester,
                           pending.id,
                           result);
    pending.id = 0;
    attention = 0;
}

int64_t admin_submit (
    uint64_t requester, unsigned action, uint64_t target
)
{
    if (!clock_ms())
    {
        return K_UNSUPPORTED;
    }
    if (pending.id)
    {
        return K_BUSY;
    }
    if (clock_ms() < retry_at)
    {
        return K_AGAIN;
    }
    int status =
        process_admin_validate(requester, action, target);
    if (status < 0)
    {
        return status;
    }
    verifier_t record;
    status = load_verifier(&record);
    password_clear(&record, sizeof(record));
    if (status < 0)
    {
        return status;
    }
    pending.id = next_id++;
    pending.requester = requester;
    pending.action = action;
    pending.target = target;
    pending.deadline = clock_ms() + APPROVAL_MS;
    pending.root_generation = vfs_root_generation();
    audit("Awaiting hardware approval for", pending.id);
    return pending.id;
}

int admin_cancel (
    uint64_t requester, uint64_t request
)
{
    if (!pending.id || pending.id != request ||
        pending.requester != requester)
    {
        return K_NOENT;
    }
    finish_request(K_CANCELLED);
    return 0;
}

void admin_requester_exit (
    uint64_t requester
)
{
    if (pending.id && pending.requester == requester)
    {
        finish_request(K_CANCELLED);
    }
}

void admin_poll (
    void
)
{
    if (!pending.id)
    {
        return;
    }
    if (clock_ms() >= pending.deadline ||
        pending.root_generation != vfs_root_generation() ||
        process_admin_validate(pending.requester,
                               pending.action,
                               pending.target))
    {
        finish_request(K_CANCELLED);
        return;
    }
    if (!attention)
    {
        return;
    }
    verifier_t record;
    int status = load_verifier(&record);
    if (!status)
    {
        status = authenticate(&record, pending.deadline);
    }
    password_clear(&record, sizeof(record));
    leave_prompt();
    if (!status)
    {
        storage_poll();
        status =
            clock_ms() >= pending.deadline ||
                    pending.root_generation !=
                        vfs_root_generation()
                ? K_CANCELLED
                : process_admin_validate(pending.requester,
                                         pending.action,
                                         pending.target);
    }
    if (status < 0)
    {
        finish_request(status);
        return;
    }
    unsigned action = pending.action;
    uint64_t target = pending.target;
    if (action == ADMIN_TERMINATE)
    {
        finish_request(process_admin_terminate(target));
    }
    else if (action == ADMIN_POWEROFF)
    {
        audit("Approved shutdown for", pending.id);
        poweroff();
        finish_request(K_UNSUPPORTED);
    }
    else
    {
        int synced = vfs_sync();
        if (synced < 0)
        {
            finish_request(synced);
            return;
        }
        audit("Approved restart for", pending.id);
        reboot();
    }
}
