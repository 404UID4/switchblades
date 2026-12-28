// An inert stand-in for NSRunningApplication. No process or Apple event.
@interface SBQuitFixture : NSObject
@property(copy) NSString *bundleIdentifier;
@property(copy) NSURL *bundleURL;
@property BOOL acceptsQuit;
@property BOOL exitsOnQuit;
@property(getter=isTerminated) BOOL terminated;
@property NSUInteger requests;
@end
@implementation SBQuitFixture
- (BOOL)terminate {
    self.requests++;
    self.terminated = self.exitsOnQuit;
    return self.acceptsQuit;
}
@end

static void test_uninstall_quit(NSString *app, NSString *bid) {
    SBUninstallPlan *p = [SBUninstallPlan new];
    p.app = app;
    p.bid = bid;
    SBQuitFixture *target = [SBQuitFixture new];
    target.bundleIdentifier = bid;
    target.bundleURL = [NSURL fileURLWithPath:@"/Other/Sample.app"];
    NSArray *live = @[target];
    p.running = @[];
    SEC_CHECK(!uninstall_quit(p, @[], 0).length);
    SEC_CHECK(uninstall_quit(p, live, 0).length); // launched after scan
    p.running = live;
    SEC_CHECK(uninstall_quit(p, live, 0).length); // another copy
    target.bundleURL = [NSURL fileURLWithPath:app];
    SEC_CHECK(uninstall_quit(p, @[], 0).length); // exit not verified
    NSArray *replacement = @[[SBQuitFixture new]];
    SEC_CHECK(uninstall_quit(p, replacement, 0).length);
    SEC_CHECK(uninstall_quit(p, [live arrayByAddingObjectsFromArray:replacement], 0).length);
    SEC_CHECK(target.requests == 0);
    SEC_CHECK(uninstall_quit(p, live, 0).length && target.requests == 1); // refused
    target.acceptsQuit = YES;
    SEC_CHECK(uninstall_quit(p, live, 0).length && target.requests == 2); // cancelled / still saving
    target.exitsOnQuit = YES;
    SEC_CHECK(!uninstall_quit(p, live, 1).length && target.requests == 3);
    SEC_CHECK(!uninstall_quit(p, @[], 0).length && target.requests == 3);
}

// Synthetic only. Exercise discovery and planning, never Trash or NSTask.
static void test_uninstall_safety_gates(NSString *tmp_root) {
    // A suffix is meaningful only inside its own folder. Never trust a
    // helper prefix, team prefix, shared group or exact display name.
    NSString *bid = @"com.example.sample";
    SEC_CHECK(uninstall_matches_bundle_id(bid, bid, @"Caches"));
    SEC_CHECK(uninstall_matches_bundle_id(@"com.example.sample.plist", bid, @"Preferences"));
    SEC_CHECK(uninstall_matches_bundle_id(@"com.example.sample.savedState", bid, @"Saved Application State"));
    SEC_CHECK(uninstall_matches_bundle_id(@"com.example.sample.88888888-1234-1234-1234-000000000000.plist", bid, @"Preferences/ByHost"));
    SEC_CHECK(!uninstall_matches_bundle_id(@"com.example.sample.helper.plist", bid, @"Preferences"));
    SEC_CHECK(!uninstall_matches_bundle_id(@"com.example.sample.helper.plist", bid, @"Preferences/ByHost"));
    SEC_CHECK(!uninstall_matches_bundle_id(@"com.example.sample2", bid, @"Caches"));
    SEC_CHECK(!uninstall_matches_bundle_id(@"TEAM.com.example.sample", bid, @"Group Containers"));
    SEC_CHECK(!uninstall_matches_bundle_id(@"TEAM.com.example.sample.data", bid, @"Group Containers"));
    SEC_CHECK(!uninstall_matches_bundle_id(@"TEAM.com.example.sample", bid, @"Caches"));
    SEC_CHECK(!uninstall_matches_bundle_id(@"slack", @"slack", @"Caches"));
    SEC_CHECK(!uninstall_matches_bundle_id(@"a.b", @"a.b", @"Caches"));
    for (NSString *name in @[@"Sample", @"sample", @"SampleHelper", @"App", @"Google", @"Helper", @"ab"]) {
        SEC_CHECK(!uninstall_matches_bundle_id(name, bid, @"Application Support"));
    }

    // 3. Removable .app validation: refuses /System, /usr, /Library/Apple, traversal, and Switchblade itself.
    SEC_CHECK(uninstall_is_removable_app_path(@"/Applications/Figma.app") == true);
    SEC_CHECK(uninstall_is_removable_app_path(@"/Users/test/Applications/Demo.app") == true);
    SEC_CHECK(uninstall_is_removable_app_path(@"/System/Applications/Safari.app") == false);
    SEC_CHECK(uninstall_is_removable_app_path(@"/System/Library/CoreServices/Finder.app") == false);
    SEC_CHECK(uninstall_is_removable_app_path(@"/Library/Apple/Something.app") == false);
    SEC_CHECK(uninstall_is_removable_app_path(@"/Applications/Switchblade.app") == false);
    SEC_CHECK(uninstall_is_removable_app_path(@"/Applications/../System/Applications/Notes.app") == false);
    SEC_CHECK(uninstall_is_removable_app_path(@"/Applications/NotAnApp") == false);

    // 4. Trash path allowlist: accepts only removable .app or direct child of allowlisted ~/Library subdir.
    NSString *fakeHome = @"/Users/fakeuser";
    SEC_CHECK(uninstall_path_is_allowed_for_trash(@"/Applications/Figma.app", fakeHome) == true);
    SEC_CHECK(uninstall_path_is_allowed_for_trash(@"/Users/fakeuser/Library/Application Support/Figma", fakeHome) == true);
    SEC_CHECK(uninstall_path_is_allowed_for_trash(@"/Users/fakeuser/Library/Preferences/com.figma.Desktop.plist", fakeHome) == true);
    SEC_CHECK(uninstall_path_is_allowed_for_trash(@"/Users/fakeuser/Library/Preferences/ByHost/com.figma.Desktop.123.plist", fakeHome) == true);
    // Reject parent dirs themselves, nested paths, traversal, Documents, Desktop, System.
    SEC_CHECK(uninstall_path_is_allowed_for_trash(@"/Users/fakeuser/Library/Application Support", fakeHome) == false);
    SEC_CHECK(uninstall_path_is_allowed_for_trash(@"/Users/fakeuser/Library/Caches/", fakeHome) == false);
    SEC_CHECK(uninstall_path_is_allowed_for_trash(@"/Users/fakeuser/Library/Application Support/Figma/sub", fakeHome) == false);
    SEC_CHECK(uninstall_path_is_allowed_for_trash(@"/Users/fakeuser/Documents/secret.txt", fakeHome) == false);
    SEC_CHECK(uninstall_path_is_allowed_for_trash(@"/Users/fakeuser/Desktop/notes.md", fakeHome) == false);
    SEC_CHECK(uninstall_path_is_allowed_for_trash(@"/Users/fakeuser/Library/Caches/../Documents/secret.txt", fakeHome) == false);
    SEC_CHECK(uninstall_path_is_allowed_for_trash(@"/Users/fakeuser", fakeHome) == false);
    SEC_CHECK(uninstall_path_is_allowed_for_trash(@"/System/Applications/Calculator.app", fakeHome) == false);

    // 5. Symlink-safe bounded size calculation.
    NSFileManager *fm = [NSFileManager defaultManager];
    NSString *dir = [tmp_root stringByAppendingPathComponent:@"uninstall-size-test"];
    SEC_CHECK([fm createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil]);
    NSData *payload = [NSMutableData dataWithLength:1234];
    SEC_CHECK([payload writeToFile:[dir stringByAppendingPathComponent:@"a.bin"] atomically:YES]);
    // Symlink pointing outside should NOT follow target size.
    SEC_CHECK([fm createSymbolicLinkAtPath:[dir stringByAppendingPathComponent:@"link"] withDestinationPath:@"/System" error:nil]);
    uint64_t sz = uninstall_path_size_bytes(dir);
    SEC_CHECK(sz >= 1234 && sz < 2000);

    char canonical[PATH_MAX];
    SEC_CHECK(realpath(tmp_root.fileSystemRepresentation, canonical) != NULL);
    NSString *prefix = [NSString stringWithUTF8String:canonical];
    NSString *app = [prefix stringByAppendingPathComponent:@"Apps/Sample.app"];
    NSString *exe = [app stringByAppendingPathComponent:@"Contents/MacOS/Sample"];
    NSString *stage = [prefix stringByAppendingPathComponent:@"Caskroom/sample-tool/2"];
    NSString *meta = [prefix stringByAppendingPathComponent:@"Caskroom/sample-tool/.metadata"];
    NSString *history = [meta stringByAppendingPathComponent:@"2/20261212/Casks"];
    NSString *brew = [prefix stringByAppendingPathComponent:@"bin/brew"];
    for (NSString *d in @[exe.stringByDeletingLastPathComponent, stage, history, brew.stringByDeletingLastPathComponent]) {
        SEC_CHECK([fm createDirectoryAtPath:d withIntermediateDirectories:YES attributes:nil error:nil]);
    }
    test_uninstall_quit(app, bid);
    NSString *info = [app stringByAppendingPathComponent:@"Contents/Info.plist"];
    SEC_CHECK([@"sample" writeToFile:info atomically:NO encoding:NSUTF8StringEncoding error:nil]);
    NSString *reviewed = uninstall_identity(info);
    SEC_CHECK(reviewed && [reviewed isEqual:uninstall_identity(info)]);
    SEC_CHECK([@"changed" writeToFile:info atomically:NO encoding:NSUTF8StringEncoding error:nil]);
    SEC_CHECK(![reviewed isEqual:uninstall_identity(info)]);
    // Copy this executable as inert fixture data, preserving executable bits.
    SEC_CHECK([fm copyItemAtPath:NSProcessInfo.processInfo.arguments.firstObject toPath:exe error:nil]);
    SEC_CHECK([fm copyItemAtPath:exe toPath:brew error:nil]);
    NSDictionary *agent = @{@"Label":@"com.example.sample.login", @"ProgramArguments":@[exe], @"RunAtLoad":@YES};
    NSString *file = @"com.example.sample.login.plist";
    SEC_CHECK([uninstall_agent_kind(agent, file, app, bid) isEqual:@"Login item"]);
    SEC_CHECK(!uninstall_agent_kind(agent, @"com.example.sample.plist", app, bid));
    SEC_CHECK(!uninstall_agent_kind(agent, file, app, @"com.example.samp"));
    SEC_CHECK(!uninstall_agent_kind(agent, file, [app stringByAppendingString:@"2"], bid));
    NSMutableDictionary *changed = agent.mutableCopy;
    changed[@"RunAtLoad"] = @NO;
    SEC_CHECK([uninstall_agent_kind(changed, file, app, bid) isEqual:@"Background item"]);
    changed[@"Program"] = brew;
    SEC_CHECK(!uninstall_agent_kind(changed, file, app, bid));
    NSString *redirect = [exe stringByAppendingString:@"Alias"];
    SEC_CHECK([fm createSymbolicLinkAtPath:redirect withDestinationPath:brew error:nil]);
    SEC_CHECK(!uninstall_identity(redirect));
    changed[@"ProgramArguments"] = @[redirect];
    changed[@"Program"] = redirect;
    SEC_CHECK(!uninstall_agent_kind(changed, file, app, bid));

    NSDictionary *receipt = @{@"source":@{@"tap":@"homebrew/cask", @"version":@"2"},
                              @"uninstall_artifacts":@[@{@"app":@[@"Sample.app"]}, @{@"zap":@[]}]};
    NSDictionary *config = @{@"explicit":@{@"appdir":app.stringByDeletingLastPathComponent}};
    NSDictionary *definition = @{@"token":@"sample-tool", @"version":@"2"};
    NSDictionary *files = @{[meta stringByAppendingPathComponent:@"INSTALL_RECEIPT.json"]:receipt,
                            [meta stringByAppendingPathComponent:@"config.json"]:config,
                            [history stringByAppendingPathComponent:@"sample-tool.json"]:definition};
    for (NSString *path in files) {
        NSData *json = [NSJSONSerialization dataWithJSONObject:files[path] options:0 error:nil];
        SEC_CHECK([json writeToFile:path atomically:NO]);
    }
    SEC_CHECK(uninstall_find_cask(app, @[prefix]).count == 0);
    SEC_CHECK([fm createSymbolicLinkAtPath:[stage stringByAppendingPathComponent:@"Sample.app"] withDestinationPath:app error:nil]);
    NSDictionary *cask = uninstall_find_cask(app, @[prefix]);
    SEC_CHECK([cask[@"token"] isEqual:@"sample-tool"] && [cask[@"zap"] boolValue]);
    SEC_CHECK(!uninstall_match_receipt(@"sample-tool", @"1", @"Sample.app", app, receipt, definition, config));
    SEC_CHECK(!uninstall_match_receipt(@"sample-tool", @"2", @"Other.app", app, receipt, definition, config));
    SEC_CHECK(!uninstall_match_receipt(@"sample-tool", @"2", @"Sample.app", app, receipt, definition, nil));
    SEC_CHECK(!uninstall_match_receipt(@"other", @"2", @"Sample.app", app, receipt, definition, config));
    SEC_CHECK(!uninstall_token(@"--force") && !uninstall_token(@"a/b") && !uninstall_token(@"a; b"));
    SEC_CHECK(([uninstall_brew_args(@"sample-tool", false) isEqual:@[@"uninstall", @"--cask", @"sample-tool"]]));
    SEC_CHECK(([uninstall_brew_args(@"sample-tool", true) isEqual:@[@"uninstall", @"--cask", @"--zap", @"sample-tool"]]));
    SEC_CHECK(uninstall_find_cask(app, (@[prefix, prefix])) == nil);

    SBUninstallPlan *plan = [SBUninstallPlan new];
    plan.scan = 42;
    plan.brew = cask;
    plan.rows = [@[@{}, @{}] mutableCopy];
    NSString *strategy;
    SEC_CHECK(uninstall_selection(plan, @"42\tbrew\t0\t1", &strategy).count == 2);
    SEC_CHECK(uninstall_selection(plan, @"42\tzap\t0", &strategy).count == 1);
    SEC_CHECK(uninstall_selection(plan, @"42\ttrash\t1", &strategy).count == 1);
    for (NSString *invalid in @[@"41\tbrew\t0", @"42\ttrash\t0", @"42\tbrew\t1", @"42\tzap\t1",
                                 @"42\tzap\t0\t1", @"42\tbrew\t0\t0", @"42\tbrew\t0\t2", @"42\tbrew\t/foo"]) {
        SEC_CHECK(!uninstall_selection(plan, invalid, &strategy));
    }
    plan.brew = @{};
    SEC_CHECK(!uninstall_selection(plan, @"42\tbrew\t0", &strategy));
    SEC_CHECK(!uninstall_selection(plan, @"42\tzap\t0", &strategy));
    SEC_CHECK(uninstall_selection(plan, @"42\ttrash\t0", &strategy).count == 1);
}
