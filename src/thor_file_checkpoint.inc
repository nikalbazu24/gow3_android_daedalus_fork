/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Included by runtime_file.c to use the guest table and mount resolver. */
#include "thor_file_checkpoint.h"

static const unsigned char file_checkpoint_magic[8] = {'T', 'H', 'O', 'R', 'F', 'I', 'L', '1'};

typedef struct {
    uint64_t device, inode, mode, size;
    int64_t mtime, ctime;
    uint64_t mtime_ns, ctime_ns;
} FileCheckpointIdentity;

typedef struct {
    uint64_t descriptor, flags, position, entries, names_bytes;
    FileCheckpointIdentity identity;
    char guest[sizeof(files[0].path)];
} FileCheckpointRecord;

_Static_assert(sizeof(FileCheckpointRecord) == 616, "asset checkpoint record layout");
_Static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "asset checkpoint is little-endian");

static FileCheckpointIdentity file_checkpoint_identity(const HostStat *info) {
    return (FileCheckpointIdentity){info->st_dev, info->st_ino, info->st_mode, info->st_size,
                                    info->st_mtim.tv_sec, info->st_ctim.tv_sec,
                                    info->st_mtim.tv_nsec, info->st_ctim.tv_nsec};
}

static int file_checkpoint_matches(const FileCheckpointIdentity *saved, const HostStat *info) {
    const FileCheckpointIdentity actual = file_checkpoint_identity(info);
    return !memcmp(saved, &actual, sizeof(actual));
}

static int file_checkpoint_consume(uint64_t *budget, uint64_t bytes) {
    if (bytes > *budget) return -1;
    *budget -= bytes;
    return 0;
}

static int file_checkpoint_path(const char *guest, char *path, size_t size) {
    char buffer[1024];
    return guest_absolute_path(guest, buffer, sizeof(buffer)) || resolve_mount_locked(buffer, path, size);
}

static int file_checkpoint_entry(const char *name, size_t length, unsigned char type) {
    return length >= 2 && length <= 256 && name[length - 1] == '\0' &&
           !memchr(name, '\0', length - 1) && !memchr(name, '/', length - 1) &&
           (type == 0 || type == 4 || type == 8 || type == 10);
}

static int file_checkpoint_collect(int descriptor, FileCheckpointRecord *record, uint64_t *budget) {
    const File *file = &files[descriptor];
    char path[1024];
    HostStat info, current;
    const int flags = fcntl(file->host, F_GETFL);
    if (!file->path_complete || !game_path(file->path) || flags < 0 ||
        (flags & O_ACCMODE) != O_RDONLY || host_fstat(file->host, &info) ||
        !(S_ISREG(info.st_mode) || (S_ISDIR(info.st_mode) && file->dir)) ||
        file_checkpoint_path(file->path, path, sizeof(path)) || host_stat(path, &current) ||
        file_checkpoint_consume(budget, sizeof(*record))) return -1;

    const FileCheckpointIdentity identity = file_checkpoint_identity(&info);
    if (!file_checkpoint_matches(&identity, &current)) return -1;
    const int64_t offset = file->dir ? (int64_t)file->position : host_lseek(file->host, 0, SEEK_CUR);
    if (offset < 0) return -1;
    record->descriptor = descriptor;
    record->flags = (flags & O_NONBLOCK ? 0x4 : 0) | ((flags & O_SYNC) == O_SYNC ? 0x80 : 0);
    record->identity = identity;
    record->position = offset;
    memcpy(record->guest, file->path, sizeof(record->guest));

    if (file->dir) {
        const Listing *dir = file->dir;
        record->entries = dir->count;
        for (size_t i = 0; i < dir->count; ++i) {
            const char *name = dir->names + dir->offsets[i];
            const size_t length = strlen(name) + 1;
            if (!file_checkpoint_entry(name, length, dir->types[i]) ||
                file_checkpoint_consume(budget, length + 3)) return -1;
            record->names_bytes += length;
        }
    }
    return 0;
}

static int file_checkpoint_emit(FILE *output, const FileCheckpointRecord *record) {
    if (fwrite(record, sizeof(*record), 1, output) != 1) return -1;
    const Listing *dir = files[record->descriptor].dir;
    if (!dir) return 0;
    for (size_t i = 0; i < dir->count; ++i) {
        const char *name = dir->names + dir->offsets[i];
        const uint16_t length = (uint16_t)(strlen(name) + 1);
        if (fwrite(&length, sizeof(length), 1, output) != 1 ||
            fputc(dir->types[i], output) == EOF || fwrite(name, length, 1, output) != 1) return -1;
    }
    return 0;
}

int thor_file_checkpoint_write(FILE *output, uint64_t budget) {
    uint64_t count = 0;
    if (!output || file_checkpoint_consume(&budget, sizeof(file_checkpoint_magic) + sizeof(count)))
        return -1;
    int result = -1;
    pthread_mutex_lock(&lock);
    for (int fd = 3; fd < MAX_FILES; ++fd) count += files[fd].used != 0;
    FileCheckpointRecord *records = count ? calloc((size_t)count, sizeof(*records)) : NULL;
    if (count && !records) goto done;
    size_t next = 0;
    for (int fd = 3; fd < MAX_FILES; ++fd) {
        if (files[fd].used && file_checkpoint_collect(fd, &records[next++], &budget)) goto done;
    }
    // Do not emit even the header if any live descriptor cannot be restored.
    if (fwrite(file_checkpoint_magic, sizeof(file_checkpoint_magic), 1, output) != 1 ||
        fwrite(&count, sizeof(count), 1, output) != 1) goto done;
    for (size_t i = 0; i < count; ++i) {
        if (file_checkpoint_emit(output, &records[i])) goto done;
    }
    if (!fflush(output)) result = 0;
done:
    free(records);
    pthread_mutex_unlock(&lock);
    return result;
}

static int file_checkpoint_listing(FILE *input, const FileCheckpointRecord *record,
                                    uint64_t *budget, File *file) {
    const uint64_t count = record->entries, bytes = record->names_bytes;
    if (count > SIZE_MAX / sizeof(size_t) || bytes > SIZE_MAX || count > bytes / 2 ||
        file_checkpoint_consume(budget, bytes) || count > *budget / 3) return -1;
    *budget -= count * 3;
    Listing *dir = calloc(1, sizeof(*dir));
    if (!dir) return -1;
    file->dir = dir;
    if (count) {
        dir->names = malloc((size_t)bytes);
        dir->types = malloc((size_t)count);
        dir->offsets = malloc((size_t)count * sizeof(*dir->offsets));
        if (!dir->names || !dir->types || !dir->offsets) return -1;
    }
    size_t at = 0;
    for (size_t i = 0; i < count; ++i) {
        uint16_t length;
        if (fread(&length, sizeof(length), 1, input) != 1 || !length || length > bytes - at) return -1;
        const int type = fgetc(input);
        char *name = dir->names + at;
        if (type == EOF || fread(name, length, 1, input) != 1 ||
            !file_checkpoint_entry(name, length, (unsigned char)type)) return -1;
        dir->offsets[i] = at;
        dir->types[i] = (unsigned char)type;
        at += length;
    }
    dir->count = (size_t)count;
    file->position = (size_t)record->position;
    return at == bytes ? 0 : -1;
}

static int file_checkpoint_reopen(FILE *input, const FileCheckpointRecord *record, uint64_t *budget,
                                  File *file) {
    if (!memchr(record->guest, '\0', sizeof(record->guest)) || !game_path(record->guest) ||
        record->identity.mode > UINT16_MAX || record->flags & ~UINT64_C(0x84) ||
        record->position > INT64_MAX || record->position > SIZE_MAX) return -1;
    const int directory = S_ISDIR(record->identity.mode);
    if (!directory && (!S_ISREG(record->identity.mode) || record->entries || record->names_bytes))
        return -1;

    char path[1024];
    HostStat info;
    if (file_checkpoint_path(record->guest, path, sizeof(path)) || host_stat(path, &info) ||
        !file_checkpoint_matches(&record->identity, &info)) return -1;
    // Avoid blocking if the asset is replaced with a FIFO between stat/open.
    const int flags = host_flags((int)record->flags) | (directory ? O_DIRECTORY : O_NONBLOCK);
    const int fd = open(path, flags);
    if (fd < 0) return -1;
    file->host = fd;
    if (host_fstat(fd, &info) || !file_checkpoint_matches(&record->identity, &info)) return -1;
    if (!directory && !(record->flags & 0x4) && fcntl(fd, F_SETFL, flags & ~O_NONBLOCK) < 0) return -1;
    if (directory) {
        if (file_checkpoint_listing(input, record, budget, file)) return -1;
    } else {
        const off_t offset = (off_t)record->position;
        if (offset < 0 || (uint64_t)offset != record->position || host_lseek(fd, offset, SEEK_SET) != offset)
            return -1;
    }
    file->used = file->path_complete = 1;
    memcpy(file->path, record->guest, sizeof(file->path));
    return 0;
}

int thor_file_checkpoint_restore(FILE *input, uint64_t budget) {
    unsigned char magic[sizeof(file_checkpoint_magic)];
    uint64_t count;
    if (!input || file_checkpoint_consume(&budget, sizeof(magic) + sizeof(count)) ||
        fread(magic, sizeof(magic), 1, input) != 1 || memcmp(magic, file_checkpoint_magic, sizeof(magic)) ||
        fread(&count, sizeof(count), 1, input) != 1 || count > MAX_FILES - 3 ||
        count > budget / sizeof(FileCheckpointRecord)) return -1;

    typedef struct { File file; size_t descriptor; } StagedFile;
    StagedFile *staged = count ? calloc((size_t)count, sizeof(*staged)) : NULL;
    if (count && !staged) return -1;
    size_t started = 0;
    int result = -1;
    pthread_mutex_lock(&lock);
    for (int fd = 3; fd < MAX_FILES; ++fd) {
        if (files[fd].used) goto done;
    }
    size_t previous = 2;
    for (size_t i = 0; i < count; ++i) {
        FileCheckpointRecord record;
        if (file_checkpoint_consume(&budget, sizeof(record)) ||
            fread(&record, sizeof(record), 1, input) != 1 ||
            record.descriptor <= previous || record.descriptor >= MAX_FILES) goto done;
        staged[i].descriptor = previous = (size_t)record.descriptor;
        staged[i].file.host = -1;
        ++started;
        if (file_checkpoint_reopen(input, &record, &budget, &staged[i].file)) goto done;
    }
    if (fgetc(input) != EOF || ferror(input)) goto done;

    for (size_t i = 0; i < count; ++i) files[staged[i].descriptor] = staged[i].file;
    result = 0;
done:
    if (result) {
        for (size_t i = 0; i < started; ++i) {
            if (staged[i].file.host >= 0) close(staged[i].file.host);
            free_listing(staged[i].file.dir);
        }
    }
    pthread_mutex_unlock(&lock);
    free(staged);
    return result;
}
