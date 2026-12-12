// mini_speakers_bar.m
// Lightweight native macOS Menu Bar companion app for mini-speakers.
// Connects to bt_a2dp_sink's local HTTP API (default http://127.0.0.1:8787)
// to display connected device, codec, Now Playing, live L/R sync stats,
// Gaming (25 ms) vs Music (38 ms) latency toggle, EQ presets, and media controls.

#import <Cocoa/Cocoa.h>

@interface MiniSpeakersBarApp : NSObject <NSApplicationDelegate, NSMenuDelegate>
@property (nonatomic, strong) NSString *baseURL;
@property (nonatomic, strong) NSStatusItem *statusItem;
@property (nonatomic, strong) NSMenu *menu;
@property (nonatomic, strong) NSDictionary *state;
@property (nonatomic, assign) BOOL reachable;
@property (nonatomic, strong) NSTimer *pollTimer;

// Dynamic menu items
@property (nonatomic, strong) NSMenuItem *statusLineItem;
@property (nonatomic, strong) NSMenuItem *nowPlayingItem;
@property (nonatomic, strong) NSMenuItem *syncLineItem;
@property (nonatomic, strong) NSMenuItem *playPauseItem;
@property (nonatomic, strong) NSMenuItem *nextItem;
@property (nonatomic, strong) NSMenuItem *prevItem;
@property (nonatomic, strong) NSMenuItem *volumeMenuItem;
@property (nonatomic, strong) NSArray<NSMenuItem *> *latencyItems;
@property (nonatomic, strong) NSArray<NSMenuItem *> *eqItems;
@property (nonatomic, strong) NSArray<NSMenuItem *> *volItems;
@end

@implementation MiniSpeakersBarApp

- (instancetype)initWithBaseURL:(NSString *)url {
    if ((self = [super init])) {
        _baseURL = url ?: @"http://127.0.0.1:8787";
    }
    return self;
}

- (void)applicationDidFinishLaunching:(NSNotification *)note {
    (void)note;
    self.statusItem = [[NSStatusBar systemStatusBar] statusItemWithLength:NSVariableStatusItemLength];
    [self updateIconForStreaming:NO reachable:NO];

    self.menu = [[NSMenu alloc] initWithTitle:@"mini-speakers"];
    self.menu.delegate = self;
    self.menu.autoenablesItems = NO;

    self.statusLineItem = [[NSMenuItem alloc] initWithTitle:@"Connecting to mini-speakers..." action:nil keyEquivalent:@""];
    self.statusLineItem.enabled = NO;
    [self.menu addItem:self.statusLineItem];

    self.nowPlayingItem = [[NSMenuItem alloc] initWithTitle:@"" action:nil keyEquivalent:@""];
    self.nowPlayingItem.enabled = NO;
    self.nowPlayingItem.hidden = YES;
    [self.menu addItem:self.nowPlayingItem];

    self.syncLineItem = [[NSMenuItem alloc] initWithTitle:@"Sync: --" action:nil keyEquivalent:@""];
    self.syncLineItem.enabled = NO;
    [self.menu addItem:self.syncLineItem];

    [self.menu addItem:[NSMenuItem separatorItem]];

    // Media Controls (AVRCP)
    self.playPauseItem = [[NSMenuItem alloc] initWithTitle:@"Play / Pause" action:@selector(onTogglePlay:) keyEquivalent:@""];
    self.playPauseItem.target = self;
    [self.menu addItem:self.playPauseItem];

    self.nextItem = [[NSMenuItem alloc] initWithTitle:@"Next Track" action:@selector(onNextTrack:) keyEquivalent:@""];
    self.nextItem.target = self;
    [self.menu addItem:self.nextItem];

    self.prevItem = [[NSMenuItem alloc] initWithTitle:@"Previous Track" action:@selector(onPrevTrack:) keyEquivalent:@""];
    self.prevItem.target = self;
    [self.menu addItem:self.prevItem];

    [self.menu addItem:[NSMenuItem separatorItem]];

    // Latency Mode
    NSMenuItem *latHdr = [[NSMenuItem alloc] initWithTitle:@"Sync Latency Mode" action:nil keyEquivalent:@""];
    latHdr.enabled = NO;
    [self.menu addItem:latHdr];

    NSMenuItem *lat25 = [[NSMenuItem alloc] initWithTitle:@"Gaming (25 ms)" action:@selector(onSelectLatency:) keyEquivalent:@""];
    lat25.target = self; lat25.tag = 25;
    NSMenuItem *lat38 = [[NSMenuItem alloc] initWithTitle:@"Switch / Low (38 ms)" action:@selector(onSelectLatency:) keyEquivalent:@""];
    lat38.target = self; lat38.tag = 38;
    NSMenuItem *lat80 = [[NSMenuItem alloc] initWithTitle:@"Smooth AAC / Music (80 ms)" action:@selector(onSelectLatency:) keyEquivalent:@""];
    lat80.target = self; lat80.tag = 80;
    self.latencyItems = @[ lat25, lat38, lat80 ];
    for (NSMenuItem *it in self.latencyItems) [self.menu addItem:it];

    [self.menu addItem:[NSMenuItem separatorItem]];

    // EQ Presets
    NSMenuItem *eqHdr = [[NSMenuItem alloc] initWithTitle:@"Speaker EQ Preset" action:nil keyEquivalent:@""];
    eqHdr.enabled = NO;
    [self.menu addItem:eqHdr];

    NSArray<NSArray<NSString *> *> *eqDefs = @[
        @[ @"Mini Boost", @"mini" ],
        @[ @"Gaming",     @"gaming" ],
        @[ @"Warm",       @"warm" ],
        @[ @"Bass Cut",   @"basscut" ],
        @[ @"Voice",      @"vocal" ],
        @[ @"Flat (Off)", @"flat" ]
    ];
    NSMutableArray<NSMenuItem *> *eqArr = [NSMutableArray array];
    for (NSArray<NSString *> *def in eqDefs) {
        NSMenuItem *it = [[NSMenuItem alloc] initWithTitle:def[0] action:@selector(onSelectEq:) keyEquivalent:@""];
        it.target = self;
        it.representedObject = def[1];
        [self.menu addItem:it];
        [eqArr addObject:it];
    }
    self.eqItems = eqArr;

    [self.menu addItem:[NSMenuItem separatorItem]];

    // Volume Submenu
    self.volumeMenuItem = [[NSMenuItem alloc] initWithTitle:@"Volume: 100%" action:nil keyEquivalent:@""];
    NSMenu *volSub = [[NSMenu alloc] initWithTitle:@"Volume"];
    NSArray<NSNumber *> *vols = @[ @100, @85, @70, @50, @30, @15, @0 ];
    NSMutableArray<NSMenuItem *> *vArr = [NSMutableArray array];
    for (NSNumber *v in vols) {
        NSString *t = (v.intValue == 0) ? @"Mute (0%)" : [NSString stringWithFormat:@"%d%%", v.intValue];
        NSMenuItem *it = [[NSMenuItem alloc] initWithTitle:t action:@selector(onSelectVolume:) keyEquivalent:@""];
        it.target = self;
        it.tag = v.integerValue;
        [volSub addItem:it];
        [vArr addObject:it];
    }
    self.volItems = vArr;
    self.volumeMenuItem.submenu = volSub;
    [self.menu addItem:self.volumeMenuItem];

    [self.menu addItem:[NSMenuItem separatorItem]];

    NSMenuItem *openWeb = [[NSMenuItem alloc] initWithTitle:@"Open Live Visualizer (Web UI)..."
                                                     action:@selector(onOpenWebUI:)
                                              keyEquivalent:@"o"];
    openWeb.target = self;
    [self.menu addItem:openWeb];

    NSMenuItem *quitItem = [[NSMenuItem alloc] initWithTitle:@"Quit Menu Bar"
                                                      action:@selector(terminate:)
                                               keyEquivalent:@"q"];
    quitItem.target = NSApp;
    [self.menu addItem:quitItem];

    self.statusItem.menu = self.menu;

    [self pollState];
    self.pollTimer = [NSTimer scheduledTimerWithTimeInterval:1.0
                                                      target:self
                                                    selector:@selector(pollState)
                                                    userInfo:nil
                                                     repeats:YES];
    [[NSRunLoop currentRunLoop] addTimer:self.pollTimer forMode:NSRunLoopCommonModes];
}

- (void)updateIconForStreaming:(BOOL)streaming reachable:(BOOL)reachable {
    NSStatusBarButton *btn = self.statusItem.button;
    if (!btn) return;
    NSString *sym = !reachable ? @"speaker.slash" : (streaming ? @"hifispeaker.2.fill" : @"hifispeaker.2");
    NSImage *img = [NSImage imageWithSystemSymbolName:sym accessibilityDescription:@"mini-speakers"];
    if (img) {
        img.template = YES;
        btn.image = img;
        btn.title = @"";
    } else {
        btn.title = streaming ? @"♪" : @"🔊";
    }
}

- (void)menuWillOpen:(NSMenu *)menu {
    (void)menu;
    [self pollState];
}

- (void)postPath:(NSString *)path {
    NSURL *url = [NSURL URLWithString:[self.baseURL stringByAppendingString:path]];
    NSMutableURLRequest *req = [NSMutableURLRequest requestWithURL:url];
    req.HTTPMethod = @"POST";
    req.timeoutInterval = 1.0;
    [[[NSURLSession sharedSession] dataTaskWithRequest:req completionHandler:^(NSData *d, NSURLResponse *r, NSError *e) {
        (void)d; (void)r; (void)e;
        dispatch_async(dispatch_get_main_queue(), ^{
            [self pollState];
        });
    }] resume];
}

- (void)pollState {
    NSURL *url = [NSURL URLWithString:[self.baseURL stringByAppendingString:@"/api/state"]];
    NSMutableURLRequest *req = [NSMutableURLRequest requestWithURL:url];
    req.timeoutInterval = 0.8;
    [[[NSURLSession sharedSession] dataTaskWithRequest:req completionHandler:^(NSData *data, NSURLResponse *r, NSError *err) {
        (void)r;
        NSDictionary *parsed = nil;
        if (!err && data) {
            parsed = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            if ([parsed isKindOfClass:[NSDictionary class]]) {
                self.reachable = YES;
                self.state = parsed;
            } else {
                self.reachable = NO;
                self.state = nil;
            }
            [self refreshMenuUI];
        });
    }] resume];
}

- (void)refreshMenuUI {
    if (!self.reachable || !self.state) {
        [self updateIconForStreaming:NO reachable:NO];
        self.statusLineItem.title = @"○ bt_a2dp_sink offline";
        self.nowPlayingItem.hidden = YES;
        self.syncLineItem.title = @"Start bt_a2dp_sink to connect";
        self.playPauseItem.enabled = NO;
        self.nextItem.enabled = NO;
        self.prevItem.enabled = NO;
        return;
    }

    NSDictionary *d = self.state;
    BOOL connected = [d[@"connected"] boolValue];
    BOOL streaming = [d[@"streaming"] boolValue];
    BOOL avrcp     = [d[@"avrcp"] boolValue];
    BOOL hasPeer   = [d[@"has_peer"] boolValue];
    BOOL encrypted = [d[@"encrypted"] boolValue];
    NSString *dev  = [d[@"device_name"] isKindOfClass:[NSString class]] ? d[@"device_name"] : @"";
    NSString *codec = [d[@"codec"] isKindOfClass:[NSString class]] ? d[@"codec"] : @"Idle";
    double bitrate  = [d[@"bitrate_kbps"] doubleValue];
    double targetMs = [d[@"target_ms"] doubleValue];
    double bufFill  = [d[@"buf_fill_ms"] doubleValue];
    double bufTgt   = [d[@"buf_target_ms"] doubleValue];
    unsigned long long underruns = [d[@"underruns"] unsignedLongLongValue];
    int playStatus  = [d[@"play_status"] intValue];
    int volPct      = [d[@"volume_pct"] intValue];
    NSString *eq    = [d[@"eq_preset"] isKindOfClass:[NSString class]] ? d[@"eq_preset"] : @"mini";
    NSString *title = [d[@"title"] isKindOfClass:[NSString class]] ? d[@"title"] : @"";
    NSString *artist = [d[@"artist"] isKindOfClass:[NSString class]] ? d[@"artist"] : @"";

    [self updateIconForStreaming:streaming reachable:YES];

    NSString *devPart = dev.length > 0 ? [NSString stringWithFormat:@"%@ · ", dev] : @"";
    if (streaming) {
        self.statusLineItem.title = [NSString stringWithFormat:@"● %@%@ (%.0f kbps)", devPart, codec, bitrate];
    } else if (connected) {
        self.statusLineItem.title = [NSString stringWithFormat:@"◐ %@Connected (Idle)", devPart];
    } else {
        self.statusLineItem.title = @"○ Waiting for Bluetooth device...";
    }

    if (title.length > 0) {
        NSString *np = artist.length > 0
            ? [NSString stringWithFormat:@"♪ %@ — %@", title, artist]
            : [NSString stringWithFormat:@"♪ %@", title];
        if (np.length > 52) np = [[np substringToIndex:51] stringByAppendingString:@"…"];
        self.nowPlayingItem.title = np;
        self.nowPlayingItem.hidden = NO;
    } else {
        self.nowPlayingItem.hidden = YES;
    }

    BOOL peerOnline = [d[@"peer_online"] boolValue];
    double peerRtt  = [d[@"peer_rtt_ms"] doubleValue];
    unsigned long long peerUr = [d[@"peer_underruns"] unsignedLongLongValue];
    unsigned long long peerDrops = [d[@"peer_drops"] unsignedLongLongValue];
    NSString *pairInfo;
    if (hasPeer) {
        if (peerOnline) {
            pairInfo = [NSString stringWithFormat:@"Left ● %.1fms (%llu ur/%llu drop)%@",
                        peerRtt, peerUr, peerDrops, encrypted ? @" · AES" : @""];
        } else {
            pairInfo = @"Left ○ Offline";
        }
    } else {
        pairInfo = @"Single Mac";
    }
    self.syncLineItem.title = [NSString stringWithFormat:@"Sync %.1f/%.1f ms · %@ (R %llu ur)",
                               bufFill, bufTgt, pairInfo, underruns];

    self.playPauseItem.title = (playStatus == 1) ? @"Pause" : @"Play";
    self.playPauseItem.enabled = avrcp;
    self.nextItem.enabled = avrcp;
    self.prevItem.enabled = avrcp;

    for (NSMenuItem *it in self.latencyItems) {
        it.state = (fabs((double)it.tag - targetMs) < 4.0) ? NSControlStateValueOn : NSControlStateValueOff;
    }
    for (NSMenuItem *it in self.eqItems) {
        NSString *p = (NSString *)it.representedObject;
        it.state = [p isEqualToString:eq] ? NSControlStateValueOn : NSControlStateValueOff;
    }

    self.volumeMenuItem.title = [NSString stringWithFormat:@"Volume: %d%%", volPct];
    for (NSMenuItem *it in self.volItems) {
        it.state = (labs(it.tag - volPct) <= 4) ? NSControlStateValueOn : NSControlStateValueOff;
    }
}

- (void)onTogglePlay:(id)sender { (void)sender; [self postPath:@"/api/media/toggle"]; }
- (void)onNextTrack:(id)sender  { (void)sender; [self postPath:@"/api/media/next"]; }
- (void)onPrevTrack:(id)sender  { (void)sender; [self postPath:@"/api/media/prev"]; }

- (void)onSelectLatency:(NSMenuItem *)sender {
    [self postPath:[NSString stringWithFormat:@"/api/latency?ms=%ld", (long)sender.tag]];
}

- (void)onSelectEq:(NSMenuItem *)sender {
    NSString *preset = (NSString *)sender.representedObject;
    if (preset) [self postPath:[NSString stringWithFormat:@"/api/eq?preset=%@", preset]];
}

- (void)onSelectVolume:(NSMenuItem *)sender {
    [self postPath:[NSString stringWithFormat:@"/api/volume?pct=%ld", (long)sender.tag]];
}

- (void)onOpenWebUI:(id)sender {
    (void)sender;
    NSURL *url = [NSURL URLWithString:self.baseURL];
    if (url) [[NSWorkspace sharedWorkspace] openURL:url];
}

@end

int main(int argc, const char *argv[]) {
    @autoreleasepool {
        NSString *baseURL = @"http://127.0.0.1:8787";
        for (int i = 1; i < argc; i++) {
            if (strcmp(argv[i], "--url") == 0 && i + 1 < argc) {
                baseURL = [NSString stringWithUTF8String:argv[++i]];
            }
        }
        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyAccessory];
        MiniSpeakersBarApp *delegate = [[MiniSpeakersBarApp alloc] initWithBaseURL:baseURL];
        app.delegate = delegate;
        [app run];
    }
    return 0;
}
