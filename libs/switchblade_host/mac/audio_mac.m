// CoreAudio output and input switching, system volume and mute for Switchblade (libs/switchblade_host/mac/audio_mac.m):
// - one TSV snapshot of the default devices, volume, mute, streams per direction and optional opaque UID hash
// - switching the default output or input on the system object (no permissions, under 1 ms)
// - volume through the virtual main volume, falling back to the main element or channels 1 and 2
// Blood never calls the setters in demo, headless or test runs.
#import <Foundation/Foundation.h>
#import <CoreAudio/CoreAudio.h>
#import <AudioToolbox/AudioToolbox.h>
#include <CommonCrypto/CommonDigest.h>
#include "switchblade_abi.h"
#include "switchblade_mac_util.h"

#define AUDIO_MAX_DEVICES 64u
#define AUDIO_NAME_MAX_BYTES 159u
#define AUDIO_UID_HASH_BYTES 16u
#define AUDIO_UID_HASH_HEX 32u

static AudioObjectPropertyAddress audio_addr(AudioObjectPropertySelector sel, AudioObjectPropertyScope scope, AudioObjectPropertyElement el) {
    AudioObjectPropertyAddress a = { sel, scope, el };
    return a;
}

static AudioObjectID audio_default_device(bool input) {
    AudioObjectPropertyAddress a = audio_addr(
        input ? kAudioHardwarePropertyDefaultInputDevice : kAudioHardwarePropertyDefaultOutputDevice,
        kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain);
    AudioObjectID dev = kAudioObjectUnknown;
    UInt32 size = sizeof(dev);
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, 0, NULL, &size, &dev) != noErr) return kAudioObjectUnknown;
    return dev;
}

static bool audio_has_streams(AudioObjectID dev, AudioObjectPropertyScope scope) {
    AudioObjectPropertyAddress a = audio_addr(kAudioDevicePropertyStreams, scope, kAudioObjectPropertyElementMain);
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(dev, &a, 0, NULL, &size) != noErr) return false;
    return size >= sizeof(AudioStreamID);
}

static NSString *audio_device_name(AudioObjectID dev) {
    AudioObjectPropertyAddress a = audio_addr(kAudioObjectPropertyName, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain);
    CFStringRef name = NULL;
    UInt32 size = sizeof(name);
    if (AudioObjectGetPropertyData(dev, &a, 0, NULL, &size, &name) != noErr || !name) return @"";
    return (__bridge_transfer NSString *)name;
}

// Hash a CoreAudio device UID into a 32-char lowercase hex SHA-256 prefix with domain separation so
// raw UIDs, MAC addresses and serial numbers never leave this translation unit.
static bool audio_hash_uid(NSString *uid, char out_hex[AUDIO_UID_HASH_HEX + 1u]) {
    if (!uid || uid.length == 0 || !out_hex) return false;
    NSData *d = g2_utf8_data_lossy(uid);
    if (!d || d.length == 0 || d.length > (NSUInteger)UINT32_MAX) return false;
    static const char k_domain[] = "switchblade:audio-uid:v1:";
    static const char k_hex[] = "0123456789abcdef";
    CC_SHA256_CTX ctx;
    unsigned char digest[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256_Init(&ctx);
    CC_SHA256_Update(&ctx, k_domain, (CC_LONG)(sizeof(k_domain) - 1u));
    CC_SHA256_Update(&ctx, d.bytes, (CC_LONG)d.length);
    CC_SHA256_Final(digest, &ctx);
    for (size_t i = 0; i < AUDIO_UID_HASH_BYTES; i++) {
        out_hex[i * 2u] = k_hex[digest[i] >> 4u];
        out_hex[i * 2u + 1u] = k_hex[digest[i] & 0x0Fu];
    }
    out_hex[AUDIO_UID_HASH_HEX] = '\0';
    return true;
}

static bool audio_device_uid_hash(AudioObjectID dev, char out_hex[AUDIO_UID_HASH_HEX + 1u]) {
    AudioObjectPropertyAddress a = audio_addr(kAudioDevicePropertyDeviceUID, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain);
    if (!AudioObjectHasProperty(dev, &a)) return false;
    CFStringRef uid = NULL;
    UInt32 size = sizeof(uid);
    if (AudioObjectGetPropertyData(dev, &a, 0, NULL, &size, &uid) != noErr || !uid) return false;
    NSString *ns = (__bridge_transfer NSString *)uid;
    return audio_hash_uid(ns, out_hex);
}

typedef struct {
    AudioObjectID id;
    bool has_hash;
    char uid_hash[AUDIO_UID_HASH_HEX + 1u];
} AudioSeenDev;

static AudioSeenDev g_audio_seen[AUDIO_MAX_DEVICES];
static UInt32 g_audio_seen_count = 0u;

// Reject recycled AudioObjectIDs (e.g. after coreaudiod restarts inside the cache TTL) so Blood
// reloads and re-resolves by UID hash instead of switching a different device.
static bool audio_seen_uid_matches(AudioObjectID dev) {
    for (UInt32 i = 0; i < g_audio_seen_count; i++) {
        if (g_audio_seen[i].id == dev) {
            @autoreleasepool {
                char cur[AUDIO_UID_HASH_HEX + 1u];
                bool has_hash = audio_device_uid_hash(dev, cur);
                return has_hash == g_audio_seen[i].has_hash &&
                    (!has_hash || memcmp(cur, g_audio_seen[i].uid_hash, AUDIO_UID_HASH_HEX) == 0);
            }
        }
    }
    return false;
}

static const char *audio_transport_word(AudioObjectID dev) {
    AudioObjectPropertyAddress a = audio_addr(kAudioDevicePropertyTransportType, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain);
    UInt32 t = 0;
    UInt32 size = sizeof(t);
    if (AudioObjectGetPropertyData(dev, &a, 0, NULL, &size, &t) != noErr) return "other";
    switch (t) {
        case kAudioDeviceTransportTypeBuiltIn: return "builtin";
        case kAudioDeviceTransportTypeBluetooth:
        case kAudioDeviceTransportTypeBluetoothLE: return "bluetooth";
        case kAudioDeviceTransportTypeUSB: return "usb";
        case kAudioDeviceTransportTypeAirPlay: return "airplay";
        case kAudioDeviceTransportTypeVirtual:
        case kAudioDeviceTransportTypeAggregate:
        case kAudioDeviceTransportTypeAutoAggregate: return "virtual";
        default: return "other";
    }
}

static bool audio_get_f32(AudioObjectID dev, AudioObjectPropertyAddress a, Float32 *out) {
    if (!AudioObjectHasProperty(dev, &a)) return false;
    Float32 v = 0.0f;
    UInt32 size = sizeof(v);
    if (AudioObjectGetPropertyData(dev, &a, 0, NULL, &size, &v) != noErr) return false;
    *out = v;
    return true;
}

static bool audio_settable(AudioObjectID dev, AudioObjectPropertyAddress a) {
    if (!AudioObjectHasProperty(dev, &a)) return false;
    Boolean settable = false;
    return AudioObjectIsPropertySettable(dev, &a, &settable) == noErr && settable;
}

// The output volume of dev from 0 to 1: the virtual main volume, else the main element, else the mean
// of channels 1 and 2.
static bool audio_get_volume(AudioObjectID dev, Float32 *out) {
    if (audio_get_f32(dev, audio_addr(kAudioHardwareServiceDeviceProperty_VirtualMainVolume, kAudioObjectPropertyScopeOutput, kAudioObjectPropertyElementMain), out)) return true;
    if (audio_get_f32(dev, audio_addr(kAudioDevicePropertyVolumeScalar, kAudioObjectPropertyScopeOutput, kAudioObjectPropertyElementMain), out)) return true;
    Float32 l = 0.0f, r = 0.0f;
    bool hl = audio_get_f32(dev, audio_addr(kAudioDevicePropertyVolumeScalar, kAudioObjectPropertyScopeOutput, 1), &l);
    bool hr = audio_get_f32(dev, audio_addr(kAudioDevicePropertyVolumeScalar, kAudioObjectPropertyScopeOutput, 2), &r);
    if (hl && hr) { *out = (l + r) * 0.5f; return true; }
    if (hl) { *out = l; return true; }
    if (hr) { *out = r; return true; }
    return false;
}

static bool audio_get_mute(AudioObjectID dev) {
    AudioObjectPropertyAddress a = audio_addr(kAudioDevicePropertyMute, kAudioObjectPropertyScopeOutput, kAudioObjectPropertyElementMain);
    if (!AudioObjectHasProperty(dev, &a)) return false;
    UInt32 m = 0;
    UInt32 size = sizeof(m);
    if (AudioObjectGetPropertyData(dev, &a, 0, NULL, &size, &m) != noErr) return false;
    return m != 0;
}

static bool audio_set_f32(AudioObjectID dev, AudioObjectPropertyAddress a, Float32 v) {
    if (!audio_settable(dev, a)) return false;
    return AudioObjectSetPropertyData(dev, &a, 0, NULL, sizeof(v), &v) == noErr;
}

static bool audio_set_volume_scalar(AudioObjectID dev, Float32 v) {
    if (audio_set_f32(dev, audio_addr(kAudioHardwareServiceDeviceProperty_VirtualMainVolume, kAudioObjectPropertyScopeOutput, kAudioObjectPropertyElementMain), v)) return true;
    if (audio_set_f32(dev, audio_addr(kAudioDevicePropertyVolumeScalar, kAudioObjectPropertyScopeOutput, kAudioObjectPropertyElementMain), v)) return true;
    bool l = audio_set_f32(dev, audio_addr(kAudioDevicePropertyVolumeScalar, kAudioObjectPropertyScopeOutput, 1), v);
    bool r = audio_set_f32(dev, audio_addr(kAudioDevicePropertyVolumeScalar, kAudioObjectPropertyScopeOutput, 2), v);
    return l || r;
}

static bool audio_set_mute_flag(AudioObjectID dev, bool muted) {
    AudioObjectPropertyAddress a = audio_addr(kAudioDevicePropertyMute, kAudioObjectPropertyScopeOutput, kAudioObjectPropertyElementMain);
    if (!audio_settable(dev, a)) return false;
    UInt32 m = muted ? 1u : 0u;
    return AudioObjectSetPropertyData(dev, &a, 0, NULL, sizeof(m), &m) == noErr;
}

static void audio_append_dev_with_uid(NSMutableString *out, AudioObjectID dev, bool input, AudioObjectID def, const char *transport, NSString *name, const char *uid_hash) {
    // NSString's %s interprets bytes in the system encoding, not necessarily UTF-8.
    NSString *clean = g2_tsv_field_ns(name, AUDIO_NAME_MAX_BYTES);
    if (clean.length == 0) return;
    if (uid_hash && uid_hash[0] != '\0') {
        [out appendFormat:@"DEV\t%u\t%s\t%d\t%s\t%@\t%s\n", (unsigned)dev, input ? "in" : "out", dev == def ? 1 : 0, transport, clean, uid_hash];
    } else {
        [out appendFormat:@"DEV\t%u\t%s\t%d\t%s\t%@\n", (unsigned)dev, input ? "in" : "out", dev == def ? 1 : 0, transport, clean];
    }
}

static void audio_append_dev(NSMutableString *out, AudioObjectID dev, bool input, AudioObjectID def, const char *transport, NSString *name) {
    audio_append_dev_with_uid(out, dev, input, def, transport, name, NULL);
}

uint64_t switchblade_mac_audio_read(uint8_t *buf, uint64_t cap) {
    if (!buf || cap == 0) return 0;
    @autoreleasepool {
        AudioObjectID def_out = audio_default_device(false);
        AudioObjectID def_in = audio_default_device(true);
        Float32 vol = 0.0f;
        bool has_vol = def_out != kAudioObjectUnknown && audio_get_volume(def_out, &vol);
        bool muted = def_out != kAudioObjectUnknown && audio_get_mute(def_out);
        long pct = has_vol ? lroundf(vol * 100.0f) : 0;
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        NSMutableString *out = [NSMutableString stringWithFormat:@"VOL\t%ld\t%d\t%d\n", pct, muted ? 1 : 0, has_vol ? 1 : 0];

        g_audio_seen_count = 0u;
        AudioObjectPropertyAddress a = audio_addr(kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain);
        UInt32 size = 0;
        if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &a, 0, NULL, &size) == noErr && size >= sizeof(AudioObjectID)) {
            UInt32 n = size / (UInt32)sizeof(AudioObjectID);
            if (n > AUDIO_MAX_DEVICES) n = AUDIO_MAX_DEVICES;
            AudioObjectID ids[AUDIO_MAX_DEVICES];
            size = n * (UInt32)sizeof(AudioObjectID);
            if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, 0, NULL, &size, ids) == noErr) {
                n = size / (UInt32)sizeof(AudioObjectID);
                if (n > AUDIO_MAX_DEVICES) n = AUDIO_MAX_DEVICES;
                char hashes[AUDIO_MAX_DEVICES][AUDIO_UID_HASH_HEX + 1u];
                bool has_hash[AUDIO_MAX_DEVICES];
                for (UInt32 i = 0; i < n; i++) {
                    has_hash[i] = audio_device_uid_hash(ids[i], hashes[i]);
                    AudioSeenDev *seen = &g_audio_seen[g_audio_seen_count++];
                    seen->id = ids[i];
                    seen->has_hash = has_hash[i];
                    if (seen->has_hash) memcpy(seen->uid_hash, hashes[i], sizeof(seen->uid_hash));
                }
                for (UInt32 pass = 0; pass < 2; pass++) {
                    bool input = pass == 1;
                    for (UInt32 i = 0; i < n; i++) {
                        AudioObjectID dev = ids[i];
                        if (!audio_has_streams(dev, input ? kAudioObjectPropertyScopeInput : kAudioObjectPropertyScopeOutput)) continue;
                        if (has_hash[i]) {
                            audio_append_dev_with_uid(out, dev, input, input ? def_in : def_out, audio_transport_word(dev), audio_device_name(dev), hashes[i]);
                        } else {
                            audio_append_dev(out, dev, input, input ? def_in : def_out, audio_transport_word(dev), audio_device_name(dev));
                        }
                    }
                }
            }
        }
        NSData *d = g2_utf8_data_lossy(out);
        if (!d || d.length == 0) return 0;
        size_t out_n = g2_utf8_floor_rows((const uint8_t *)d.bytes, (size_t)d.length, (size_t)cap, true);
        if (out_n > 0) memcpy(buf, d.bytes, out_n);
        return (uint64_t)out_n;
    }
}

uint64_t switchblade_mac_audio_set_default(uint64_t device_id, uint64_t is_input) {
    if (device_id == 0 || device_id > UINT32_MAX) return 0;
    AudioObjectID dev = (AudioObjectID)device_id;
    bool input = is_input != 0;
    if (!audio_has_streams(dev, input ? kAudioObjectPropertyScopeInput : kAudioObjectPropertyScopeOutput)) return 0;
    if (!audio_seen_uid_matches(dev)) return 0;
    AudioObjectPropertyAddress a = audio_addr(
        input ? kAudioHardwarePropertyDefaultInputDevice : kAudioHardwarePropertyDefaultOutputDevice,
        kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain);
    return AudioObjectSetPropertyData(kAudioObjectSystemObject, &a, 0, NULL, sizeof(dev), &dev) == noErr ? 1uLL : 0uLL;
}

uint64_t switchblade_mac_audio_set_volume(uint64_t pct_0_100) {
    AudioObjectID dev = audio_default_device(false);
    if (dev == kAudioObjectUnknown) return 0;
    uint64_t pct = pct_0_100 > 100 ? 100 : pct_0_100;
    bool ok = audio_set_volume_scalar(dev, (Float32)pct / 100.0f);
    if (ok && pct > 0) (void)audio_set_mute_flag(dev, false);
    return ok ? 1uLL : 0uLL;
}

static Float32 g_audio_pre_mute_vol = 0.5f;

uint64_t switchblade_mac_audio_set_mute(uint64_t muted) {
    AudioObjectID dev = audio_default_device(false);
    if (dev == kAudioObjectUnknown) return 0;
    if (audio_set_mute_flag(dev, muted != 0)) return 1;
    if (muted != 0) {
        Float32 cur = 0.0f;
        if (audio_get_volume(dev, &cur) && cur > 0.01f) g_audio_pre_mute_vol = cur;
        return audio_set_volume_scalar(dev, 0.0f) ? 1uLL : 0uLL;
    }
    return audio_set_volume_scalar(dev, g_audio_pre_mute_vol > 0.01f ? g_audio_pre_mute_vol : 0.5f) ? 1uLL : 0uLL;
}
