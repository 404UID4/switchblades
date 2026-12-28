// Exercise the production scanner without enumerating installed or running applications.
static void test_finder_catalog(NSString *tmp_root) {
    NSFileManager *fm = NSFileManager.defaultManager;
    NSString *core = [tmp_root stringByAppendingPathComponent:@"CoreServices"];
    NSString *apps = [tmp_root stringByAppendingPathComponent:@"Applications"];
    NSString *finder = [core stringByAppendingPathComponent:@"Finder.app"];
    NSString *contents = [finder stringByAppendingPathComponent:@"Contents"];
    NSString *resources = [contents stringByAppendingPathComponent:@"Resources"];
    NSString *cache = [tmp_root stringByAppendingPathComponent:@"catalog.tsv"];
    const char *path = cache.fileSystemRepresentation;
    uint8_t buf[4096];

    SEC_CHECK([fm createDirectoryAtPath:[core stringByAppendingPathComponent:@"Dock.app"]
            withIntermediateDirectories:YES attributes:nil error:nil]);
    SEC_CHECK(scan_app_roots(core, @[], nil, NO, NULL, 0, 0, buf, sizeof(buf), NULL, NULL) == 0);
    SEC_CHECK([fm createDirectoryAtPath:resources withIntermediateDirectories:YES attributes:nil error:nil]);
    NSDictionary *info = @{@"CFBundleIdentifier": @"com.apple.finder", @"CFBundleIconFile": @"Finder.icns"};
    SEC_CHECK([info writeToFile:[contents stringByAppendingPathComponent:@"Info.plist"] atomically:YES]);
    SEC_CHECK([fm createFileAtPath:[resources stringByAppendingPathComponent:@"Finder.icns"] contents:nil attributes:nil]);
    SEC_CHECK([fm createDirectoryAtPath:apps withIntermediateDirectories:YES attributes:nil error:nil]);

    // Cold start with no Applications roots, then a cached refresh and a manual reload with a link.
    char canonical[PATH_MAX];
    SEC_CHECK(realpath(finder.fileSystemRepresentation, canonical) != NULL);
    NSString *prefix = [NSString stringWithFormat:@"%@\t%s\t%@\tcom.apple.finder\tFinder\t\t\t1\t1\t0\t",
                        finder, canonical, core];
    for (int pass = 0; pass < 3; pass++) {
        if (pass == 1) {
            SEC_CHECK([fm fileExistsAtPath:cache]);
            SEC_CHECK([fm createSymbolicLinkAtPath:[apps stringByAppendingPathComponent:@"Alias.app"]
                               withDestinationPath:finder error:nil]);
        }
        NSArray *roots = pass == 0 ? @[] : @[@[apps, @3]];
        uint64_t n = scan_app_roots(core, roots, nil, NO, (const uint8_t *)path, strlen(path), pass == 2,
                                    buf, sizeof(buf), NULL, NULL);
        NSString *rows = [[NSString alloc] initWithBytes:buf length:n encoding:NSUTF8StringEncoding];
        SEC_CHECK([rows hasPrefix:prefix]);
        SEC_CHECK([rows componentsSeparatedByString:@"\n"].count == 2 && [rows hasSuffix:@"\n"]);
    }

    // Running foreground .app outside standard roots is included at priority 0, while
    // non-.app, /System/Library/, and /.Trash/ paths are ignored, and it drops once quit.
    NSString *proj = [tmp_root stringByAppendingPathComponent:@"project"];
    NSString *tool = [proj stringByAppendingPathComponent:@"Demo Tool.app"];
    NSString *toolContents = [tool stringByAppendingPathComponent:@"Contents"];
    SEC_CHECK([fm createDirectoryAtPath:toolContents withIntermediateDirectories:YES attributes:nil error:nil]);
    NSDictionary *toolInfo = @{@"CFBundleIdentifier": @"com.example.demo-tool", @"CFBundleName": @"Demo Tool"};
    SEC_CHECK([toolInfo writeToFile:[toolContents stringByAppendingPathComponent:@"Info.plist"] atomically:YES]);
    char toolCanon[PATH_MAX];
    SEC_CHECK(realpath(tool.fileSystemRepresentation, toolCanon) != NULL);
    NSString *toolCanonStr = [NSString stringWithUTF8String:toolCanon];
    NSSet<NSString *> *extras = [NSSet setWithArray:@[
        toolCanonStr,
        [NSString stringWithUTF8String:canonical],
        @"/System/Library/CoreServices/Dock.app",
        [tmp_root stringByAppendingPathComponent:@".Trash/Gone.app"],
        [proj stringByAppendingPathComponent:@"not-an-app"],
    ]];
    uint64_t en = scan_app_roots(core, @[@[apps, @3]], extras, NO, (const uint8_t *)path, strlen(path), 0,
                                 buf, sizeof(buf), NULL, NULL);
    NSString *erows = [[NSString alloc] initWithBytes:buf length:en encoding:NSUTF8StringEncoding];
    SEC_CHECK([erows componentsSeparatedByString:@"\n"].count == 3 && [erows hasSuffix:@"\n"]);
    SEC_CHECK([erows containsString:@"\tcom.example.demo-tool\tDemo Tool\t\t\t0\t0\t0\t"]);
    // Once it quits (no longer in extras), the next scan omits it.
    uint64_t qn = scan_app_roots(core, @[@[apps, @3]], nil, NO, (const uint8_t *)path, strlen(path), 0,
                                 buf, sizeof(buf), NULL, NULL);
    NSString *qrows = [[NSString alloc] initWithBytes:buf length:qn encoding:NSUTF8StringEncoding];
    SEC_CHECK([qrows componentsSeparatedByString:@"\n"].count == 2);
    SEC_CHECK(![qrows containsString:@"com.example.demo-tool"]);
}
