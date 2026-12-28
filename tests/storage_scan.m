// Linked against the real background service. No window, user data or live volume scan.
#import <Foundation/Foundation.h>
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/attr.h>
#include <sys/stat.h>
#include <sys/vnode.h>
#include <unistd.h>
#include "switchblade_internal.h"
#include "storage_cleanup.h"

// Pre-included system headers above keep storage_directory.h isolated to hooks in this test unit.
static bool test_clobber_close, test_clobber_closedir, test_clobber_free;
static int test_readdir_err;
static int (*test_bulk_fn)(int, void *, void *, size_t, uint64_t);

static int test_close(int fd) { int rc = close(fd); if (test_clobber_close) errno = EACCES; return rc; }
static int test_closedir(DIR *dir) { int rc = closedir(dir); if (test_clobber_closedir) errno = EACCES; return rc; }
static void test_free(void *ptr) { free(ptr); if (test_clobber_free) errno = EACCES; }
static struct dirent *test_readdir(DIR *dir) {
    if (test_readdir_err) { errno = test_readdir_err; return NULL; }
    return readdir(dir);
}
static int test_getattrlistbulk(int fd, void *req, void *buf, size_t cap, uint64_t opts) {
    if (test_bulk_fn) return test_bulk_fn(fd, req, buf, cap, opts);
    return getattrlistbulk(fd, req, buf, cap, opts);
}

#define close test_close
#define closedir test_closedir
#define free test_free
#define readdir test_readdir
#define getattrlistbulk test_getattrlistbulk
#include "storage_directory.h"
#undef close
#undef closedir
#undef free
#undef readdir
#undef getattrlistbulk

static dispatch_semaphore_t wake;
uint64_t switchblade_desktop_live_host(uint64_t host) { return host; }
void switchblade_desktop_notify_host(uint64_t host, int32_t code) {
    assert(host == 1 && code == SWITCHBLADE_MENU_STORAGE_READY);
    dispatch_semaphore_signal(wake);
}

static NSString *result(uint64_t seq) {
    static uint8_t bytes[512 * 1024];
    for (;;) {
        assert(!dispatch_semaphore_wait(wake, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)));
        uint64_t len = switchblade_mac_storage_read(1, bytes, sizeof(bytes));
        NSString *s = [[NSString alloc] initWithBytes:bytes length:len encoding:NSUTF8StringEncoding];
        if ([s hasPrefix:[NSString stringWithFormat:@"%llu\tdone\t", seq]] ||
            [s hasPrefix:[NSString stringWithFormat:@"%llu\terror\t", seq]]) return s;
    }
}

static void check_cleanup(NSString *base, NSFileManager *fm) {
    char resolved[PATH_MAX];
    assert(realpath(base.fileSystemRepresentation, resolved));
    NSString *home = [NSString stringWithUTF8String:resolved];
    NSString *folder = [home stringByAppendingString:@"/Downloads"];
    assert([fm createDirectoryAtPath:folder withIntermediateDirectories:YES attributes:nil error:nil]);
    NSString *file = [folder stringByAppendingString:@"/movie.mp4"];
    assert([fm createFileAtPath:file contents:nil attributes:nil]);
    struct stat a;
    assert(lstat(file.fileSystemRepresentation, &a) == 0);
    NSString *record = [NSString stringWithFormat:@"%d\t%llu\t0\t%@", a.st_dev, a.st_ino, file];
    NSString *link = [home stringByAppendingString:@"/elsewhere"];
    assert(symlink(folder.fileSystemRepresentation, link.fileSystemRepresentation) == 0);
    NSString *alias = [record stringByReplacingOccurrencesOfString:folder withString:link];
    NSString *moved = [home stringByAppendingString:@"/recycled"];
    __block int calls = 0;
    StorageRecycle recycle = ^BOOL(NSURL *url) {
        calls++;
        return [fm moveItemAtPath:url.path toPath:moved error:nil];
    };
    for (NSString *suffix in @[@"", @"/Downloads", @"/Library", @"/Library/Keychains/x", @"/.Trash/x",
                               @"/Downloads/../private", @"/a.app/Contents/x", @"/tmp\nother", @"/.ssh/key"])
        assert(!storage_cleanup_path([home stringByAppendingString:suffix], home));
    assert(!storage_cleanup_path([home stringByAppendingString:@"2/Movie"], home));
    assert(storage_cleanup_path([home stringByAppendingString:@"/Library/Caches/app"], home));
    assert(!storage_recycle_one(record, home, ^BOOL(NSURL *url) { (void)url; return NO; }));
    assert([fm fileExistsAtPath:file]);
    NSArray *batch = @[alias, @"invalid", record, record];
    NSString *mask = storage_recycle(batch, home, recycle);
    if (![mask isEqual:@"0010"]) fprintf(stderr, "recycle test: %s calls=%d errno=%d\n", mask.UTF8String, calls, errno);
    assert([mask isEqual:@"0010"]);
    assert(calls == 1 && [fm fileExistsAtPath:moved]);
    assert([fm createFileAtPath:file contents:nil attributes:nil]);
    assert(!storage_recycle_one(record, home, recycle) && calls == 1 && [fm fileExistsAtPath:file]);
}

static uint32_t test_bad_size;
static int test_bulk_calls, test_bulk_err;

static int bulk_bad_size(int fd, void *req, void *buf, size_t cap, uint64_t opts) {
    (void)fd; (void)req; (void)cap; (void)opts;
    memcpy(buf, &test_bad_size, sizeof(test_bad_size));
    return 1;
}

static int bulk_short_tail(int fd, void *req, void *buf, size_t cap, uint64_t opts) {
    (void)fd; (void)req; (void)opts;
    memset(buf, 0, cap);
    uint32_t first_size = (uint32_t)(cap - 2);
    memcpy(buf, &first_size, sizeof(first_size));
    return 2;
}

static int bulk_two_nameless(int fd, void *req, void *buf, size_t cap, uint64_t opts) {
    (void)fd; (void)req; (void)opts;
    if (test_bulk_calls++ > 0) return 0;
    memset(buf, 0, cap);
    uint32_t rec_size = (uint32_t)(sizeof(uint32_t) + sizeof(attribute_set_t));
    memcpy(buf, &rec_size, sizeof(rec_size));
    memcpy((uint8_t *)buf + rec_size, &rec_size, sizeof(rec_size));
    return 2;
}

static int bulk_second_fail(int fd, void *req, void *buf, size_t cap, uint64_t opts) {
    (void)fd; (void)req; (void)opts;
    if (test_bulk_calls++ == 0) {
        memset(buf, 0, cap);
        uint32_t rec_size = (uint32_t)(sizeof(uint32_t) + sizeof(attribute_set_t));
        memcpy(buf, &rec_size, sizeof(rec_size));
        return 1;
    }
    if (test_bulk_err) errno = test_bulk_err;
    return -1;
}

static int bulk_notsup(int fd, void *req, void *buf, size_t cap, uint64_t opts) {
    (void)fd; (void)req; (void)buf; (void)cap; (void)opts;
    errno = ENOTSUP;
    return -1;
}

static void check_errno(NSString *base, NSFileManager *fm) {
    NSString *empty = [base stringByAppendingPathComponent:@"empty"];
    NSString *reg = [base stringByAppendingPathComponent:@"outside"];
    assert([fm createDirectoryAtPath:empty withIntermediateDirectories:YES attributes:nil error:nil]);
    int dir_fd = open(empty.fileSystemRepresentation, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    int file_fd = open(reg.fileSystemRepresentation, O_RDONLY | O_CLOEXEC);
    assert(dir_fd >= 0 && file_fd >= 0);

    // Malformed bulk records must clear stale EACCES/EPERM instead of inheriting it.
    StorageLeaf leaf;
    uint8_t tiny[2] = {0};
    errno = EACCES;
    assert(!storage_decode_leaf(dir_fd, tiny, tiny + sizeof(tiny), &leaf) && errno == 0);
    attribute_set_t no_name = {0};
    errno = EPERM;
    assert(!storage_decode_leaf(dir_fd, (const uint8_t *)&no_name, (const uint8_t *)&no_name + sizeof(no_name), &leaf) && errno == 0);
    uint8_t rec[sizeof(attribute_set_t) + sizeof(attrreference_t) + 4] = {0};
    attribute_set_t with_name = { .commonattr = ATTR_CMN_NAME };
    memcpy(rec, &with_name, sizeof(with_name));
    attrreference_t ref = { .attr_dataoffset = 0, .attr_length = 2 };
    memcpy(rec + sizeof(with_name), &ref, sizeof(ref));
    errno = EACCES;
    assert(!storage_decode_leaf(dir_fd, rec, rec + sizeof(rec), &leaf) && errno == 0);
    ref = (attrreference_t){ .attr_dataoffset = (int32_t)sizeof(ref), .attr_length = 1 };
    memcpy(rec + sizeof(with_name), &ref, sizeof(ref));
    errno = EACCES;
    assert(!storage_decode_leaf(dir_fd, rec, rec + sizeof(rec), &leaf) && errno == 0);
    ref = (attrreference_t){ .attr_dataoffset = (int32_t)sizeof(ref), .attr_length = 2 };
    memcpy(rec + sizeof(with_name), &ref, sizeof(ref));
    rec[sizeof(with_name) + sizeof(ref)] = 'x';
    rec[sizeof(with_name) + sizeof(ref) + 1] = 'y';
    errno = EACCES;
    assert(!storage_decode_leaf(dir_fd, rec, rec + sizeof(rec), &leaf) && errno == 0);
    rec[sizeof(with_name) + sizeof(ref) + 1] = 0;
    attribute_set_t req_attrs = {
        .commonattr = ATTR_CMN_NAME | ATTR_CMN_DEVID | ATTR_CMN_OBJTYPE | ATTR_CMN_FLAGS | ATTR_CMN_FILEID,
    };
    memcpy(rec, &req_attrs, sizeof(req_attrs));
    errno = EACCES;
    assert(!storage_decode_leaf(dir_fd, rec, rec + sizeof(rec), &leaf) && errno == 0);
    // Valid missing name falls back to fstatat and surfaces ENOENT, not stale EACCES.
    memcpy(rec, &with_name, sizeof(with_name));
    errno = EACCES;
    assert(!storage_decode_leaf(dir_fd, rec, rec + sizeof(rec), &leaf) && errno == ENOENT);

    // Truncated frames and cleanup calls must neither keep stale errno nor clobber read errors.
    test_clobber_free = true;
    test_bulk_fn = bulk_bad_size;
    test_bad_size = 2;
    errno = EACCES;
    assert(!storage_read_directory(dir_fd, ^bool(const StorageLeaf *l) { (void)l; return true; }) && errno == 0);
    test_bad_size = 40000;
    errno = EACCES;
    assert(!storage_read_directory(dir_fd, ^bool(const StorageLeaf *l) { (void)l; return true; }) && errno == 0);

    __block int visits = 0;
    test_bulk_fn = bulk_short_tail;
    errno = EACCES;
    assert(!storage_read_directory(dir_fd, ^bool(const StorageLeaf *l) {
        assert(!l && errno == 0);
        visits++;
        errno = EACCES;
        return true;
    }) && errno == 0 && visits == 1);

    visits = 0;
    test_bulk_calls = 0;
    test_bulk_fn = bulk_two_nameless;
    errno = EACCES;
    assert(storage_read_directory(dir_fd, ^bool(const StorageLeaf *l) {
        assert(!l && errno == 0);
        visits++;
        errno = EPERM;
        return true;
    }) && visits == 2);

    test_bulk_calls = 0;
    test_bulk_err = EIO;
    test_bulk_fn = bulk_second_fail;
    assert(!storage_read_directory(dir_fd, ^bool(const StorageLeaf *l) {
        assert(!l && errno == 0);
        errno = EACCES;
        return true;
    }) && errno == EIO);

    test_bulk_calls = 0;
    test_bulk_err = 0;
    assert(!storage_read_directory(dir_fd, ^bool(const StorageLeaf *l) {
        assert(!l && errno == 0);
        errno = EACCES;
        return true;
    }) && errno == 0);

    test_bulk_fn = bulk_notsup;
    test_readdir_err = EIO;
    test_clobber_closedir = true;
    errno = EACCES;
    assert(!storage_read_directory(dir_fd, ^bool(const StorageLeaf *l) { (void)l; return true; }) && errno == EIO);
    test_readdir_err = 0;
    test_clobber_closedir = false;
    test_clobber_close = true;
    errno = EACCES;
    assert(!storage_read_directory(file_fd, ^bool(const StorageLeaf *l) { (void)l; return true; }) && errno == ENOTDIR);
    test_clobber_close = false;
    test_clobber_free = false;
    test_bulk_fn = NULL;

    close(dir_fd);
    close(file_fd);

    if (geteuid() != 0) {
        NSString *locked = [base stringByAppendingPathComponent:@"locked"];
        assert([fm createDirectoryAtPath:locked withIntermediateDirectories:YES attributes:nil error:nil]);
        assert(chmod(locked.fileSystemRepresentation, 0) == 0);
        const char *lp = locked.fileSystemRepresentation;
        NSString *res = result(switchblade_mac_storage_scan(1, (const uint8_t *)lp, strlen(lp)));
        assert([res containsString:@"\terror\t"] && [res hasSuffix:@"\t1:0:0\n"]);
        assert(chmod(locked.fileSystemRepresentation, 0700) == 0);
    }
}

int main(void) {
    @autoreleasepool {
        wake = dispatch_semaphore_create(0);
        NSFileManager *fm = NSFileManager.defaultManager;
        NSString *base = [NSTemporaryDirectory() stringByAppendingPathComponent:NSUUID.UUID.UUIDString];
        NSString *root = [base stringByAppendingPathComponent:@"root"];
        NSString *dir = [root stringByAppendingPathComponent:@"Tab\tFolder"];
        NSString *file = [dir stringByAppendingPathComponent:@"large"];
        assert([fm createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil]);
        uint8_t payload[32768];
        arc4random_buf(payload, sizeof(payload));
        NSData *data = [NSData dataWithBytes:payload length:sizeof(payload)];
        assert([data writeToFile:file atomically:NO]);
        assert(link(file.fileSystemRepresentation, [dir stringByAppendingString:@"/alias"].fileSystemRepresentation) == 0);
        assert([data writeToFile:[base stringByAppendingPathComponent:@"outside"] atomically:NO]);
        NSString *jump = [root stringByAppendingString:@"/jump"];
        assert(symlink(base.fileSystemRepresentation, jump.fileSystemRepresentation) == 0);
        const char *path = root.fileSystemRepresentation;
        uint64_t seq = switchblade_mac_storage_scan(1, (const uint8_t *)path, strlen(path));
        NSString *s = result(seq);
        struct stat a, b, c;
        assert(lstat(file.fileSystemRepresentation, &a) == 0 && lstat(dir.fileSystemRepresentation, &b) == 0 && lstat(jump.fileSystemRepresentation, &c) == 0);
        uint64_t n = (uint64_t)(a.st_blocks + b.st_blocks) * 512;
        assert(([s containsString:[NSString stringWithFormat:@"\tdone\t%llu\t", n + c.st_blocks * 512]]));
        assert(([s containsString:[NSString stringWithFormat:@"row\t%llu\t1\tTab\\tFolder\n", n]]));
        assert([s containsString:@"\t0\tjump\n"] && ![s containsString:@"outside"]);
        assert(([s containsString:[NSString stringWithFormat:@"\n0\t%llu\t0\t", (uint64_t)a.st_blocks * 512]]));
        // A sparse file must not outweigh actual allocations, and truncating the
        // list must not change the totals. Make the biggest item last by name.
        NSString *many = [base stringByAppendingPathComponent:@"many"];
        assert([fm createDirectoryAtPath:many withIntermediateDirectories:YES attributes:nil error:nil]);
        for (unsigned i = 0; i < 540; i++) {
            NSString *leaf = [NSString stringWithFormat:@"%@/item%03u", many, i];
            assert([fm createFileAtPath:leaf contents:nil attributes:nil]);
        }
        NSString *sparse = [many stringByAppendingString:@"/sparse"];
        assert([fm createFileAtPath:sparse contents:nil attributes:nil]);
        assert(truncate(sparse.fileSystemRepresentation, 1024 * 1024 * 1024) == 0);
        assert(lstat(sparse.fileSystemRepresentation, &b) == 0);
        NSString *big = [many stringByAppendingString:@"/z-large"];
        assert([data writeToFile:big atomically:NO]);
        assert(lstat(big.fileSystemRepresentation, &a) == 0);
        path = many.fileSystemRepresentation;
        seq = switchblade_mac_storage_scan(1, (const uint8_t *)path, strlen(path));
        s = result(seq);
        NSArray<NSString *> *lines = [s componentsSeparatedByString:@"\n"];
        assert(lines.count == 514 && [lines[0] hasSuffix:@"\t542"] && [lines[1] hasSuffix:@"\tz-large"]);
        assert(([lines[0] containsString:[NSString stringWithFormat:@"\tdone\t%llu\t", (uint64_t)(a.st_blocks + b.st_blocks) * 512]]));
        // Exercise multiple workers under one dominant subtree, with duplicate
        // inodes crossing branches and enough siblings to overflow the rim.
        NSString *tree = [base stringByAppendingPathComponent:@"packages"];
        NSString *cache = [tree stringByAppendingPathComponent:@"cache"];
        NSString *source = [base stringByAppendingPathComponent:@"outside"];
        uint64_t expected = 0;
        for (int i = 0; i < 16; i++) {
            NSString *group = [cache stringByAppendingPathComponent:[NSString stringWithFormat:@"g%02d", i]];
            NSString *inner = [group stringByAppendingPathComponent:@"nested"];
            assert([fm createDirectoryAtPath:inner withIntermediateDirectories:YES attributes:nil error:nil]);
            assert(link(source.fileSystemRepresentation, [inner stringByAppendingString:@"/shared"].fileSystemRepresentation) == 0);
            assert([data writeToFile:[inner stringByAppendingString:@"/payload"] atomically:NO]);
            for (NSString *item in @[group, inner, [inner stringByAppendingString:@"/payload"]]) {
                assert(lstat(item.fileSystemRepresentation, &a) == 0);
                expected += (uint64_t)a.st_blocks * 512;
            }
        }
        assert(lstat(cache.fileSystemRepresentation, &a) == 0 && lstat(source.fileSystemRepresentation, &b) == 0);
        expected += (uint64_t)(a.st_blocks + b.st_blocks) * 512;
        path = tree.fileSystemRepresentation;
        seq = switchblade_mac_storage_scan(1, (const uint8_t *)path, strlen(path));
        s = result(seq);
        lines = [s componentsSeparatedByString:@"\n"];
        assert(lines.count == 15);
        assert(([lines[0] containsString:[NSString stringWithFormat:@"\tdone\t%llu\t65\t0\t", expected]]));
        assert(([lines[1] isEqualToString:[NSString stringWithFormat:@"row\t%llu\t1\tcache", expected]]));
        for (NSUInteger i = 2; i < 14; i++) assert([lines[i] hasPrefix:@"0\t"]);
        // Start another walk, supersede it, then read only the last generation.
        assert(switchblade_mac_storage_scan(1, (const uint8_t *)path, strlen(path)) > seq);
        assert(switchblade_mac_storage_scan(1, NULL, 0) == 0);
        const char *bad = jump.fileSystemRepresentation;
        seq = switchblade_mac_storage_scan(1, (const uint8_t *)bad, strlen(bad));
        NSString *bad_res = result(seq);
        assert([bad_res containsString:@"\terror\t"] && [bad_res hasSuffix:@"\t0:1:0\n"]);
        check_errno(base, fm);
        check_cleanup(base, fm);
        assert([fm removeItemAtPath:base error:nil]);
        puts("storage: allocated bytes, hard links, symlinks, escaped names, nested parallel totals, sparse files, size ranking, bounded rows and cancellation passed");
    }
}
