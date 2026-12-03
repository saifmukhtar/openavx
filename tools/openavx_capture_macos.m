/*
 * SPDX-License-Identifier: AGPL-3.0-or-later WITH Classpath-exception-2.0
 * Copyright (c) 2026 Saif Mukhtar
 *
 * OpenAVX - Open Audio-Video eXchange
 * tools/openavx_capture_macos.m - macOS ScreenCaptureKit (NV12 + Audio) & NSStatusBar tray
 */

#if defined(__APPLE__)

#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "openavx.h"
#include "openavx_capture_color.h"
#include "openavx_cli.h"

static void oavx_macos_read_cv_colorimetry(CVImageBufferRef imgBuf, uint8_t *out_tr, uint8_t *out_mx,
                                           uint8_t *out_pr) {
    char tr_buf[64] = {0};
    char mx_buf[64] = {0};
    char pr_buf[64] = {0};
    CFTypeRef tr_ref = CVBufferCopyAttachment(imgBuf, kCVImageBufferTransferFunctionKey, NULL);
    CFTypeRef mx_ref = CVBufferCopyAttachment(imgBuf, kCVImageBufferYCbCrMatrixKey, NULL);
    CFTypeRef pr_ref = CVBufferCopyAttachment(imgBuf, kCVImageBufferColorPrimariesKey, NULL);

    if (tr_ref && CFGetTypeID(tr_ref) == CFStringGetTypeID()) {
        CFStringGetCString((CFStringRef)tr_ref, tr_buf, sizeof(tr_buf), kCFStringEncodingUTF8);
    }
    if (mx_ref && CFGetTypeID(mx_ref) == CFStringGetTypeID()) {
        CFStringGetCString((CFStringRef)mx_ref, mx_buf, sizeof(mx_buf), kCFStringEncodingUTF8);
    }
    if (pr_ref && CFGetTypeID(pr_ref) == CFStringGetTypeID()) {
        CFStringGetCString((CFStringRef)pr_ref, pr_buf, sizeof(pr_buf), kCFStringEncodingUTF8);
    }
    if (tr_ref) CFRelease(tr_ref);
    if (mx_ref) CFRelease(mx_ref);
    if (pr_ref) CFRelease(pr_ref);

    oavx_capture_color_from_cv_keys(tr_buf[0] ? tr_buf : NULL, mx_buf[0] ? mx_buf : NULL,
                                    pr_buf[0] ? pr_buf : NULL, out_tr, out_mx, out_pr);
}

@interface OAVXCaptureOutput : NSObject <SCStreamOutput, SCStreamDelegate>
@property(nonatomic, assign) oavx_stream_t *stream;
@property(nonatomic, assign) BOOL audioEnabled;
@property(nonatomic, assign) int fps;
@property(nonatomic, assign) uint64_t videoPtsNs;
@property(nonatomic, assign) uint64_t audioPtsNs;
@property(nonatomic, assign) uint8_t *p216Buf;
@property(nonatomic, assign) size_t p216Cap;
@end

@implementation OAVXCaptureOutput

- (void)dealloc {
    free(_p216Buf);
    _p216Buf = NULL;
    [super dealloc];
}

- (void)stream:(SCStream *)stream
    didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer
                   ofType:(SCStreamOutputType)type {
    (void)stream;
    if (!sampleBuffer || !CMSampleBufferIsValid(sampleBuffer) || !self.stream) {
        return;
    }

    if (type == SCStreamOutputTypeScreen) {
        CVImageBufferRef imgBuf = CMSampleBufferGetImageBuffer(sampleBuffer);
        if (!imgBuf) return;

        CVPixelBufferLockBaseAddress(imgBuf, kCVPixelBufferLock_ReadOnly);
        size_t width = CVPixelBufferGetWidth(imgBuf);
        size_t height = CVPixelBufferGetHeight(imgBuf);
        OSType fmt = CVPixelBufferGetPixelFormatType(imgBuf);

        oavx_video_frame_t vf;
        memset(&vf, 0, sizeof(vf));
        vf.width = (uint32_t)width;
        vf.height = (uint32_t)height;
        vf.scan_type = OAVX_SCAN_PROGRESSIVE;
        vf.framerate.num = (uint32_t)(self.fps > 0 ? self.fps : 60);
        vf.framerate.den = 1;
        vf.pts_ns = (int64_t)self.videoPtsNs;
        oavx_macos_read_cv_colorimetry(imgBuf, &vf.color_transfer, &vf.color_matrix, &vf.color_primaries);

        if (fmt == kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange ||
            fmt == kCVPixelFormatType_420YpCbCr10BiPlanarFullRange) {
            size_t need = width * height * 4U;
            if (self.p216Cap < need) {
                uint8_t *nb = (uint8_t *)realloc(self.p216Buf, need);
                if (nb) {
                    self.p216Buf = nb;
                    self.p216Cap = need;
                }
            }
            if (self.p216Buf && self.p216Cap >= need) {
                const uint8_t *srcY = (const uint8_t *)CVPixelBufferGetBaseAddressOfPlane(imgBuf, 0);
                const uint8_t *srcUV = (const uint8_t *)CVPixelBufferGetBaseAddressOfPlane(imgBuf, 1);
                size_t sY = CVPixelBufferGetBytesPerRowOfPlane(imgBuf, 0);
                size_t sUV = CVPixelBufferGetBytesPerRowOfPlane(imgBuf, 1);
                oavx_capture_p010_to_p216(srcY, sY, srcUV, sUV, self.p216Buf, (uint32_t)width, (uint32_t)height);
                vf.fourcc = OAVX_FOURCC_VIDEO_TYPE_P216;
                vf.planes[0] = self.p216Buf;
                vf.planes[1] = self.p216Buf + width * height * 2U;
                vf.strides[0] = width * 2U;
                vf.strides[1] = width * 2U;
            }
        } else if (fmt == kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange ||
                   fmt == kCVPixelFormatType_420YpCbCr8BiPlanarFullRange) {
            vf.fourcc = OAVX_FOURCC_VIDEO_TYPE_NV12;
            vf.planes[0] = (uint8_t *)CVPixelBufferGetBaseAddressOfPlane(imgBuf, 0);
            vf.planes[1] = (uint8_t *)CVPixelBufferGetBaseAddressOfPlane(imgBuf, 1);
            vf.strides[0] = CVPixelBufferGetBytesPerRowOfPlane(imgBuf, 0);
            vf.strides[1] = CVPixelBufferGetBytesPerRowOfPlane(imgBuf, 1);
        } else {
            vf.fourcc = OAVX_FOURCC_VIDEO_TYPE_BGRA;
            vf.planes[0] = (uint8_t *)CVPixelBufferGetBaseAddress(imgBuf);
            vf.strides[0] = CVPixelBufferGetBytesPerRow(imgBuf);
        }

        if (vf.planes[0]) {
            oavx_stream_send_video(self.stream, &vf);
            self.videoPtsNs += 1000000000ULL / (uint64_t)(self.fps > 0 ? self.fps : 60);
        }
        CVPixelBufferUnlockBaseAddress(imgBuf, kCVPixelBufferLock_ReadOnly);
    }
#if defined(__MAC_13_0)
    else if (type == SCStreamOutputTypeAudio && self.audioEnabled) {
        CMFormatDescriptionRef fmtDesc = CMSampleBufferGetFormatDescription(sampleBuffer);
        const AudioStreamBasicDescription *asbd =
            fmtDesc ? CMAudioFormatDescriptionGetStreamBasicDescription(fmtDesc) : NULL;
        CMBlockBufferRef blockBuf = CMSampleBufferGetDataBuffer(sampleBuffer);
        if (!asbd || !blockBuf) return;

        size_t totalLen = 0;
        char *dataPtr = NULL;
        if (CMBlockBufferGetDataPointer(blockBuf, 0, NULL, &totalLen, &dataPtr) != kCMBlockBufferNoErr || !dataPtr) {
            return;
        }

        uint32_t sr = asbd->mSampleRate > 0 ? (uint32_t)asbd->mSampleRate : 48000;
        uint32_t ch = asbd->mChannelsPerFrame > 0 ? (uint32_t)asbd->mChannelsPerFrame : 2;
        uint32_t frames = (uint32_t)CMSampleBufferGetNumSamples(sampleBuffer);
        if (frames == 0 || frames > 8192) return;

        float left[8192];
        float right[8192];
        const float *src = (const float *)dataPtr;
        bool isNonInterleaved = (asbd->mFormatFlags & kAudioFormatFlagIsNonInterleaved) != 0;

        if (isNonInterleaved) {
            memcpy(left, src, frames * sizeof(float));
            if (ch > 1 && totalLen >= frames * 2 * sizeof(float)) {
                memcpy(right, src + frames, frames * sizeof(float));
            } else {
                memcpy(right, left, frames * sizeof(float));
            }
        } else {
            for (uint32_t i = 0; i < frames; ++i) {
                left[i] = src[i * ch];
                right[i] = (ch > 1) ? src[i * ch + 1] : left[i];
            }
        }

        oavx_audio_frame_t af;
        memset(&af, 0, sizeof(af));
        af.sample_rate = sr;
        af.channels = 2;
        af.frames = frames;
        af.format = OAVX_AUDIO_FMT_FLT_PLANAR;
        af.planes[0] = left;
        af.planes[1] = right;
        af.stride_bytes = frames * sizeof(float);
        af.pts_ns = (int64_t)self.audioPtsNs;
        oavx_stream_send_audio(self.stream, &af);
        self.audioPtsNs += ((uint64_t)frames * 1000000000ULL) / sr;
    }
#endif
}

- (void)stream:(SCStream *)stream didStopWithError:(NSError *)error {
    (void)stream;
    if (error) {
        oavx_log_write(OAVX_LOG_WARN, "capture", "ScreenCaptureKit stream stopped: %s",
                       [[error localizedDescription] UTF8String]);
    }
}

@end

static volatile bool g_mac_running = true;

int openavx_capture_macos_run(const char *stream_name, int display_index, bool audio_enabled, bool cloud_mode,
                              const char *passphrase, int fps, volatile int *external_running) {
    @autoreleasepool {
        if (@available(macOS 12.3, *)) {
            __block SCShareableContent *content = nil;
            __block NSError *contentErr = nil;
            dispatch_semaphore_t sem = dispatch_semaphore_create(0);
            [SCShareableContent getShareableContentWithCompletionHandler:^(SCShareableContent *sc, NSError *err) {
                content = [sc retain];
                contentErr = [err retain];
                dispatch_semaphore_signal(sem);
            }];
            dispatch_semaphore_wait(sem, DISPATCH_TIME_FOREVER);

            if (contentErr || !content || content.displays.count == 0) {
                oavx_log_write(OAVX_LOG_ERROR, "capture",
                               "ScreenCaptureKit unavailable or Screen Recording permission denied");
                if (content) [content release];
                if (contentErr) [contentErr release];
                return 1;
            }

            NSUInteger idx = (display_index >= 0 && (NSUInteger)display_index < content.displays.count)
                                 ? (NSUInteger)display_index
                                 : 0;
            SCDisplay *disp = content.displays[idx];
            BOOL isHdrDisplay = NO;
            CGColorSpaceRef dispCs = CGDisplayCopyColorSpace(disp.displayID);
            if (dispCs) {
                isHdrDisplay = CGColorSpaceUsesITUR_2100TF(dispCs) ? YES : NO;
                CGColorSpaceRelease(dispCs);
            }

            oavx_context_t *ctx = oavx_context_create();
            if (!ctx) {
                [content release];
                return 1;
            }

            oavx_stream_config_t scfg;
            oavx_stream_config_init(&scfg);
            scfg.name = stream_name;
            scfg.direction = OAVX_DIR_TRANSMIT;
            scfg.clock_sync = true;
            scfg.passphrase = (passphrase && passphrase[0]) ? passphrase : NULL;
            if (isHdrDisplay) {
                scfg.transport = cloud_mode ? OAVX_TRANSPORT_RUDP : OAVX_TRANSPORT_TCP;
                scfg.video_codec_fourcc = OAVX_FOURCC_VIDEO_TYPE_HEVC;
                scfg.video_bitrate_kbps = cloud_mode ? 6000 : 25000;
                scfg.keyframe_interval = (uint32_t)(fps * (cloud_mode ? 2 : 1));
            } else if (cloud_mode) {
                scfg.transport = OAVX_TRANSPORT_RUDP;
                scfg.video_codec_fourcc = OAVX_FOURCC_VIDEO_TYPE_H264;
                scfg.video_bitrate_kbps = 6000;
                scfg.keyframe_interval = (uint32_t)(fps * 2);
            } else {
                scfg.transport = OAVX_TRANSPORT_TCP;
                scfg.video_codec_fourcc = OAVX_FOURCC_VIDEO_TYPE_SHQ2;
            }

            oavx_stream_t *stream = oavx_stream_open(ctx, &scfg);
            if (!stream) {
                oavx_context_destroy(ctx);
                [content release];
                return 1;
            }
            if (!cloud_mode) {
                oavx_stream_set_video_quality(stream, 90);
                oavx_stream_set_audio_compression(stream, OAVX_AUDIO_COMPRESSION_OFF, 0);
            } else {
                oavx_stream_set_audio_compression(stream, OAVX_AUDIO_COMPRESSION_ADAPTIVE, 128);
            }

            SCContentFilter *filter = [[SCContentFilter alloc] initWithDisplay:disp excludingWindows:@[]];
            SCStreamConfiguration *cfg = [[SCStreamConfiguration alloc] init];
            cfg.width = disp.width;
            cfg.height = disp.height;
            cfg.pixelFormat = isHdrDisplay ? kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange
                                           : kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
            cfg.minimumFrameInterval = CMTimeMake(1, fps > 0 ? fps : 60);
            cfg.queueDepth = 3;
            if (@available(macOS 13.0, *)) {
                cfg.capturesAudio = audio_enabled ? YES : NO;
                cfg.sampleRate = 48000;
                cfg.channelCount = 2;
            }

            OAVXCaptureOutput *output = [[OAVXCaptureOutput alloc] init];
            output.stream = stream;
            output.audioEnabled = audio_enabled ? YES : NO;
            output.fps = fps;

            SCStream *scStream = [[SCStream alloc] initWithFilter:filter configuration:cfg delegate:output];
            dispatch_queue_t q = dispatch_queue_create("org.openavx.capture", DISPATCH_QUEUE_SERIAL);
            [scStream addStreamOutput:output type:SCStreamOutputTypeScreen sampleHandlerQueue:q error:nil];
            if (@available(macOS 13.0, *)) {
                if (audio_enabled) {
                    [scStream addStreamOutput:output type:SCStreamOutputTypeAudio sampleHandlerQueue:q error:nil];
                }
            }

            __block BOOL started = NO;
            dispatch_semaphore_t startSem = dispatch_semaphore_create(0);
            [scStream startCaptureWithCompletionHandler:^(NSError *err) {
                started = (err == nil);
                dispatch_semaphore_signal(startSem);
            }];
            dispatch_semaphore_wait(startSem, DISPATCH_TIME_FOREVER);

            if (started) {
                openavx_cli_header("capture");
                openavx_cli_kv("Stream", "%s", stream_name);
                openavx_cli_kv("Display", "Monitor %lu (%lux%lu @ %dfps, NV12)", (unsigned long)idx,
                               (unsigned long)disp.width, (unsigned long)disp.height, fps);
                openavx_cli_kv("Mode", "%s", cloud_mode ? "Cloud (H.264 + RUDP)" : "LAN (SpeedHQ + TCP)");
                openavx_cli_kv("Audio", "%s", audio_enabled ? "ScreenCaptureKit Audio" : "Disabled");

                while (g_mac_running && (!external_running || *external_running)) {
                    usleep(50000);
                }

                dispatch_semaphore_t stopSem = dispatch_semaphore_create(0);
                [scStream stopCaptureWithCompletionHandler:^(NSError *err) {
                    (void)err;
                    dispatch_semaphore_signal(stopSem);
                }];
                dispatch_semaphore_wait(stopSem, DISPATCH_TIME_FOREVER);
            }

            [scStream release];
            [output release];
            [cfg release];
            [filter release];
            [content release];
            oavx_stream_close(stream);
            oavx_context_destroy(ctx);
            return started ? 0 : 1;
        } else {
            oavx_log_write(OAVX_LOG_ERROR, "capture", "ScreenCaptureKit requires macOS 12.3 or newer");
            return 1;
        }
    }
}

@interface OAVXTrayController : NSObject
@property(nonatomic, retain) NSStatusItem *statusItem;
@property(nonatomic, assign) BOOL capturing;
@property(nonatomic, assign) BOOL cloudMode;
@property(nonatomic, assign) BOOL audioEnabled;
@property(nonatomic, assign) int displayIndex;
@property(nonatomic, assign) int fps;
@property(nonatomic, copy) NSString *streamName;
@property(nonatomic, copy) NSString *passphrase;
@end

static volatile int g_mac_tray_running = 0;
static pthread_t g_mac_tray_thread;

static void *mac_tray_worker(void *arg) {
    OAVXTrayController *ctrl = (OAVXTrayController *)arg;
    openavx_capture_macos_run([ctrl.streamName UTF8String], ctrl.displayIndex, ctrl.audioEnabled, ctrl.cloudMode,
                              [ctrl.passphrase UTF8String], ctrl.fps, &g_mac_tray_running);
    return NULL;
}

@implementation OAVXTrayController

- (void)rebuildMenu {
    NSMenu *menu = [[[NSMenu alloc] init] autorelease];
    NSMenuItem *toggle = [[[NSMenuItem alloc] initWithTitle:(self.capturing ? @"Stop Capture" : @"Start Capture")
                                                     action:@selector(toggleCapture:)
                                              keyEquivalent:@""] autorelease];
    [toggle setTarget:self];
    [menu addItem:toggle];
    [menu addItem:[NSMenuItem separatorItem]];

    NSMenuItem *lan = [[[NSMenuItem alloc] initWithTitle:@"Mode: LAN (SpeedHQ + TCP)"
                                                  action:@selector(selectLan:)
                                           keyEquivalent:@""] autorelease];
    [lan setTarget:self];
    [lan setState:(!self.cloudMode ? NSControlStateValueOn : NSControlStateValueOff)];
    [menu addItem:lan];

    NSMenuItem *cloud = [[[NSMenuItem alloc] initWithTitle:@"Mode: Cloud (H.264 + RUDP)"
                                                    action:@selector(selectCloud:)
                                             keyEquivalent:@""] autorelease];
    [cloud setTarget:self];
    [cloud setState:(self.cloudMode ? NSControlStateValueOn : NSControlStateValueOff)];
    [menu addItem:cloud];

    NSMenuItem *aud = [[[NSMenuItem alloc] initWithTitle:@"System Audio"
                                                  action:@selector(toggleAudio:)
                                           keyEquivalent:@""] autorelease];
    [aud setTarget:self];
    [aud setState:(self.audioEnabled ? NSControlStateValueOn : NSControlStateValueOff)];
    [menu addItem:aud];
    [menu addItem:[NSMenuItem separatorItem]];

    for (int i = 0; i < 3; ++i) {
        NSString *t = [NSString stringWithFormat:@"Monitor %d", i];
        NSMenuItem *di = [[[NSMenuItem alloc] initWithTitle:t action:@selector(selectDisplay:) keyEquivalent:@""]
            autorelease];
        [di setTag:i];
        [di setTarget:self];
        [di setState:(self.displayIndex == i ? NSControlStateValueOn : NSControlStateValueOff)];
        [menu addItem:di];
    }

    [menu addItem:[NSMenuItem separatorItem]];
    NSMenuItem *quit = [[[NSMenuItem alloc] initWithTitle:@"Quit" action:@selector(quitApp:) keyEquivalent:@"q"]
        autorelease];
    [quit setTarget:self];
    [menu addItem:quit];

    [self.statusItem setMenu:menu];
}

- (void)stopWorker {
    if (self.capturing) {
        g_mac_tray_running = 0;
        pthread_join(g_mac_tray_thread, NULL);
        self.capturing = NO;
    }
}

- (void)toggleCapture:(id)sender {
    (void)sender;
    if (self.capturing) {
        [self stopWorker];
    } else {
        g_mac_tray_running = 1;
        self.capturing = YES;
        pthread_create(&g_mac_tray_thread, NULL, mac_tray_worker, self);
    }
    [self rebuildMenu];
}

- (void)selectLan:(id)sender {
    (void)sender;
    self.cloudMode = NO;
    [self rebuildMenu];
}

- (void)selectCloud:(id)sender {
    (void)sender;
    self.cloudMode = YES;
    [self rebuildMenu];
}

- (void)toggleAudio:(id)sender {
    (void)sender;
    self.audioEnabled = !self.audioEnabled;
    [self rebuildMenu];
}

- (void)selectDisplay:(id)sender {
    self.displayIndex = (int)[(NSMenuItem *)sender tag];
    [self rebuildMenu];
}

- (void)quitApp:(id)sender {
    (void)sender;
    [self stopWorker];
    [NSApp terminate:nil];
}

@end

int openavx_capture_macos_tray(const char *stream_name, int display_index, bool audio_enabled, bool cloud_mode,
                               const char *passphrase, int fps) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];

        OAVXTrayController *ctrl = [[OAVXTrayController alloc] init];
        ctrl.streamName = [NSString stringWithUTF8String:(stream_name ? stream_name : "OpenAVX Capture")];
        ctrl.displayIndex = display_index;
        ctrl.audioEnabled = audio_enabled;
        ctrl.cloudMode = cloud_mode;
        ctrl.passphrase = [NSString stringWithUTF8String:(passphrase ? passphrase : "")];
        ctrl.fps = fps;

        ctrl.statusItem = [[NSStatusBar systemStatusBar] statusItemWithLength:NSVariableStatusItemLength];
        [ctrl.statusItem.button setTitle:@"AVX"];
        [ctrl rebuildMenu];

        [NSApp run];
        [ctrl release];
        return 0;
    }
}

#endif /* __APPLE__ */
