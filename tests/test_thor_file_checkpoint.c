/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "runtime.h"
#include "thor_file_checkpoint.h"

#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <string.h>

enum { Budget = 32768, Asset = 3, Mod = 5, Directory = 6 };

int32_t *runtime_errno(void) {
    static int32_t value;
    return &value;
}

int32_t runtime_guest_errno(int error) { return error; }

uintptr_t runtime_lookup(const RuntimeExport *table, size_t count, const char *name) {
    for (size_t i = 0; i < count; ++i) {
        if (!strcmp(table[i].name, name)) return (uintptr_t)table[i].function;
    }
    return 0;
}

static unsigned host_descriptors(void) {
    DIR *dir = opendir("/proc/self/fd");
    assert(dir);
    unsigned count = 0;
    while (readdir(dir)) ++count;
    assert(closedir(dir) == 0);
    return count;
}

static void write_snapshot(FILE *output, FILE *expected) {
    assert(runtime_file_open("/app0/asset", 0, 0) == Asset);
    const int gap = (int)runtime_file_open("asset", 0, 0);
    assert(gap == 4 && runtime_file_open("/hostapp/mod", 4, 0) == Mod);
    assert(runtime_file_open("/app0/entries", 0x20000, 0) == Directory);
    assert(runtime_file_close(gap) == 0);
    char bytes[512];
    assert(runtime_file_read(Asset, bytes, 4) == 4 && !memcmp(bytes, "init", 4));
    assert(runtime_file_lseek(Mod, 2, SEEK_SET) == 2);
    int64_t cursor = -1;
    assert(runtime_file_getdents(Directory, bytes, sizeof(bytes), &cursor) > 0 && cursor == 0);
    const int save = (int)runtime_file_open("/data/user-save", 0x202, 0644);
    assert(save == gap && runtime_file_write(save, "save", 4) == 4);
    assert(thor_file_checkpoint_write(output, Budget) != 0 && ftell(output) == 0);
    assert(runtime_file_close(save) == 0);
    assert(thor_file_checkpoint_write(output, 16) != 0 && ftell(output) == 0);
    assert(thor_file_checkpoint_write(output, Budget) == 0);
    assert(runtime_file_lseek(Asset, 0, SEEK_CUR) == 4 && runtime_file_lseek(Mod, 0, SEEK_CUR) == 2);
    int64_t read;
    while ((read = runtime_file_getdents(Directory, bytes, sizeof(bytes), &cursor)) > 0) {
        assert(cursor > 0 && fwrite(bytes, (size_t)read, 1, expected) == 1);
    }
    assert(read == 0 && ftell(expected) > 0);
}

static void check_snapshot(FILE *input, FILE *expected) {
    assert(thor_file_checkpoint_restore(input, Budget) == 0);
    char bytes[512], reference[512];
    assert(runtime_file_read(4, bytes, 1) == -EBADF);
    assert(runtime_file_read(Asset, bytes, 4) == 4 && !memcmp(bytes, "next", 4));
    assert(runtime_file_pread(Mod, bytes, 2, 0) == 2 && !memcmp(bytes, "mo", 2));
    assert(runtime_file_read(Mod, bytes, 3) == 3 && !memcmp(bytes, "ded", 3));
    int64_t cursor = -1, read;
    while ((read = runtime_file_getdents(Directory, bytes, sizeof(bytes), &cursor)) > 0) {
        assert(cursor > 0 && fread(reference, (size_t)read, 1, expected) == 1);
        assert(!memcmp(bytes, reference, (size_t)read));
    }
    assert(read == 0 && fgetc(expected) == EOF && !ferror(expected));
    assert(runtime_file_open("asset", 0, 0) == 4);
    assert(runtime_file_close(4) == 0);
    assert(runtime_file_lseek(Asset, 0, SEEK_CUR) == 8);
    rewind(input);
    assert(thor_file_checkpoint_restore(input, Budget) != 0);
    assert(runtime_file_lseek(Asset, 0, SEEK_CUR) == 8);
}

int main(int argc, char **argv) {
    assert(argc == 6);
    const int capture = !strcmp(argv[1], "capture");
    runtime_file_configure(argv[2], argv[3]);
    FILE *checkpoint = fopen(argv[4], capture ? "wb" : "rb");
    FILE *expected = fopen(argv[5], capture ? "wb" : "rb");
    assert(checkpoint && expected);
    if (capture) {
        write_snapshot(checkpoint, expected);
    } else if (!strcmp(argv[1], "restore")) {
        check_snapshot(checkpoint, expected);
    } else {
        assert(!strcmp(argv[1], "reject"));
        const unsigned descriptors = host_descriptors();
        char byte;
        assert(thor_file_checkpoint_restore(checkpoint, Budget) != 0);
        assert(host_descriptors() == descriptors);
        assert(runtime_file_read(Asset, &byte, 1) == -EBADF);
        assert(runtime_file_read(Mod, &byte, 1) == -EBADF);
        assert(runtime_file_read(Directory, &byte, 1) == -EBADF);
        assert(runtime_file_open("asset", 0, 0) == Asset);
        assert(runtime_file_close(Asset) == 0);
    }
    for (int fd = 3; fd <= Directory; ++fd) runtime_file_close(fd);
    assert(fclose(checkpoint) == 0 && fclose(expected) == 0);
}
