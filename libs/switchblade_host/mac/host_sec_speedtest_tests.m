// Included by host_sec_tests.m. Exercise the final pipe read of a long speed test
// without connecting to a server. Other scripts must still keep the first 32 KiB.
static void test_speedtest_capture(void) {
    // A line-buffered child sees a terminal only on output. The callback
    // must precede exit and exclude the unterminated next reading.
    __block NSString *first = nil;
    int code = -1;
    NSString *result = gui2_subtask_run_streaming(@"/bin/sh",
        @[@"-c", @"test -t 1 && ! test -t 0 || exit 1; printf 'Download: 4 Mbps\\rUpl'; /bin/sleep 0.4; printf 'oad: 2 Mbps\\n'"],
        nil, nil, nil, nil, ^(NSString *lines) { if (!first) first = lines; }, 3, &code);
    SEC_CHECK(code == 0 && [first isEqualToString:@"Download: 4 Mbps\r"]);
    SEC_CHECK([result containsString:@"Upload: 2 Mbps"]);
    gui2_scripts_push_progress(@"speedtest:1:1", 0, @"first");
    gui2_scripts_push_progress(@"speedtest:1:1", 0, @"latest");
    gui2_scripts_push_result_record(@"other", 0, 0, @"done");
    uint8_t wire[256];
    uint64_t n1 = switchblade_mac_script_read(0, wire, sizeof wire);
    SEC_CHECK(n1 > 0uLL && n1 <= sizeof wire && memmem(wire, (size_t)n1, "other\tdone", 10) != NULL);
    uint64_t n2 = switchblade_mac_script_read(0, wire, sizeof wire);
    SEC_CHECK(n2 > 0uLL && n2 <= sizeof wire && memmem(wire, (size_t)n2, "speedtest:1:1:live\tlatest", 25) != NULL);

    NSData *summary = [@"\rDownload: 88.2 Mbps\nUpload: 8.7 Mbps\n" dataUsingEncoding:NSUTF8StringEncoding];
    for (int tail = 0; tail <= 1; tail++) {
        NSPipe *pipe = [NSPipe pipe];
        [pipe.fileHandleForWriting writeData:summary];
        [pipe.fileHandleForWriting closeFile];
        NSMutableData *buffer = [NSMutableData dataWithLength:SCRIPT_OUTPUT_MAX];
        SEC_CHECK(subtask_io_loop(pipe.fileHandleForReading.fileDescriptor, NULL, nil, subtask_now_s() + 1, tail != 0, buffer, nil));
        SEC_CHECK(buffer.length == SCRIPT_OUTPUT_MAX);
        NSData *end = [buffer subdataWithRange:NSMakeRange(buffer.length - summary.length, summary.length)];
        SEC_CHECK([end isEqualToData:summary] == (tail != 0));
    }
}
