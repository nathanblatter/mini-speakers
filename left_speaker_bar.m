// left_speaker_bar.m
// Lightweight native macOS menu bar monitor for bt_udp_rx (Left Mac mini speaker).
// Polls http://127.0.0.1:8788/api/state and provides a 1-click link to the live dashboard.

#import <Cocoa/Cocoa.h>

@interface LeftSpeakerBarApp : NSObject <NSApplicationDelegate, NSMenuDelegate>
@property (nonatomic, strong) NSString *baseURL;
@property (nonatomic, strong) NSStatusItem *statusItem;
@property (nonatomic, strong) NSMenu *menu;
@property (nonatomic, strong) NSMenuItem *statusLineItem;
@property (nonatomic, strong) NSMenuItem *linkLineItem;
@property (nonatomic, strong) NSMenuItem *syncLineItem;
@property (nonatomic, strong) NSMenuItem *hwLineItem;
@property (nonatomic, strong) NSTimer *pollTimer;
@property (nonatomic, strong) NSDictionary *state;
@property (nonatomic, assign) BOOL reachable;
@end

@implementation LeftSpeakerBarApp

- (instancetype)initWithBaseURL:(NSString *)url {
    if ((self = [super init])) {
        _baseURL = url ?: @"http://127.0.0.1:8788";
    }
    return self;
}

- (void)applicationDidFinishLaunching:(NSNotification *)notification {
    (void)notification;
    self.statusItem = [[NSStatusBar systemStatusBar] statusItemWithLength:NSVariableStatusItemLength];
    [self updateIconForStreaming:NO linked:NO reachable:NO];

    self.menu = [[NSMenu alloc] initWithTitle:@"Left Speaker"];
    self.menu.delegate = self;
    self.menu.autoenablesItems = NO;

    self.statusLineItem = [[NSMenuItem alloc] initWithTitle:@"Connecting to bt_udp_rx..." action:nil keyEquivalent:@""];
    self.statusLineItem.enabled = NO;
    [self.menu addItem:self.statusLineItem];

    self.linkLineItem = [[NSMenuItem alloc] initWithTitle:@"Right mini: —" action:nil keyEquivalent:@""];
    self.linkLineItem.enabled = NO;
    [self.menu addItem:self.linkLineItem];

    self.syncLineItem = [[NSMenuItem alloc] initWithTitle:@"Sync: —" action:nil keyEquivalent:@""];
    self.syncLineItem.enabled = NO;
    [self.menu addItem:self.syncLineItem];

    self.hwLineItem = [[NSMenuItem alloc] initWithTitle:@"CoreAudio: —" action:nil keyEquivalent:@""];
    self.hwLineItem.enabled = NO;
    [self.menu addItem:self.hwLineItem];

    [self.menu addItem:[NSMenuItem separatorItem]];

    NSMenuItem *openUi = [[NSMenuItem alloc] initWithTitle:@"Open Left Speaker Dashboard..."
                                                    action:@selector(onOpenDashboard:)
                                             keyEquivalent:@"o"];
    openUi.target = self;
    [self.menu addItem:openUi];

    [self.menu addItem:[NSMenuItem separatorItem]];

    NSMenuItem *quitItem = [[NSMenuItem alloc] initWithTitle:@"Quit Left Speaker Bar"
                                                      action:@selector(onQuit:)
                                               keyEquivalent:@"q"];
    quitItem.target = self;
    [self.menu addItem:quitItem];

    self.statusItem.menu = self.menu;

    [self pollState];
    self.pollTimer = [NSTimer scheduledTimerWithTimeInterval:1.5
                                                      target:self
                                                    selector:@selector(pollState)
                                                    userInfo:nil
                                                     repeats:YES];
}

- (void)updateIconForStreaming:(BOOL)streaming linked:(BOOL)linked reachable:(BOOL)reachable {
    NSStatusBarButton *btn = self.statusItem.button;
    if (!btn) return;
    NSString *sym = @"hifispeaker.fill";
    if (!reachable) sym = @"speaker.slash";
    else if (streaming) sym = @"hifispeaker.and.arrow.forward.fill";
    else if (!linked) sym = @"hifispeaker";

    NSImage *img = [NSImage imageWithSystemSymbolName:sym accessibilityDescription:@"Left Speaker"];
    if (img) {
        [img setTemplate:YES];
        btn.image = img;
        btn.title = @" L";
    } else {
        btn.title = streaming ? @"♪ L" : @"🔊 L";
    }
}

- (void)menuWillOpen:(NSMenu *)menu {
    (void)menu;
    [self pollState];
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
            [self refreshUI];
        });
    }] resume];
}

- (void)refreshUI {
    if (!self.reachable || !self.state) {
        [self updateIconForStreaming:NO linked:NO reachable:NO];
        self.statusLineItem.title = @"○ bt_udp_rx offline";
        self.linkLineItem.title = @"Start bt_udp_rx to receive Left channel";
        self.syncLineItem.title = @"Sync: —";
        self.hwLineItem.title = @"CoreAudio: —";
        return;
    }

    NSDictionary *d = self.state;
    BOOL streaming = [d[@"streaming"] boolValue];
    long long pingAgo = [d[@"last_ping_ago_ms"] longLongValue];
    BOOL linked = (pingAgo >= 0 && pingAgo < 6500);
    BOOL encrypted = [d[@"encrypted"] boolValue];
    NSString *sender = [d[@"sender_ip"] isKindOfClass:[NSString class]] ? d[@"sender_ip"] : @"";
    double bufFill = [d[@"buf_fill_ms"] doubleValue];
    double bufTgt  = [d[@"buf_target_ms"] doubleValue];
    double tgtMs   = [d[@"target_ms"] doubleValue];
    double hwLat   = [d[@"hw_lat_ms"] doubleValue];
    int ioBuf      = [d[@"io_buffer_frames"] intValue];
    double pll     = [d[@"pll_rate"] doubleValue];
    unsigned long long ur = [d[@"underruns"] unsignedLongLongValue];
    unsigned long long drops = [d[@"drops"] unsignedLongLongValue];
    unsigned long long pkts = [d[@"rx_pkts"] unsignedLongLongValue];

    [self updateIconForStreaming:streaming linked:linked reachable:YES];

    if (streaming) {
        self.statusLineItem.title = [NSString stringWithFormat:@"● Left Speaker Live (%llu pkts)", pkts];
    } else if (linked) {
        self.statusLineItem.title = @"◐ Left Speaker Ready (Idle)";
    } else {
        self.statusLineItem.title = @"○ Waiting for Right Mac mini...";
    }

    self.linkLineItem.title = linked
        ? [NSString stringWithFormat:@"Right Mini: %@ · Linked (%s)", sender.length ? sender : @"connected", encrypted ? "AES-256" : "Plain"]
        : [NSString stringWithFormat:@"Right Mini: Waiting (%s)", encrypted ? "AES-256" : "Plain"];

    self.syncLineItem.title = [NSString stringWithFormat:@"Sync %.1f/%.1f ms (Tgt %.0f) · %.4fx · %llu ur / %llu drop",
                               bufFill, bufTgt, tgtMs, pll, ur, drops];
    self.hwLineItem.title = [NSString stringWithFormat:@"CoreAudio 48 kHz · HW %.2f ms (%d frames)", hwLat, ioBuf];
}

- (void)onOpenDashboard:(id)sender {
    (void)sender;
    [[NSWorkspace sharedWorkspace] openURL:[NSURL URLWithString:self.baseURL]];
}

- (void)onQuit:(id)sender {
    (void)sender;
    [NSApp terminate:nil];
}

@end

int main(int argc, const char *argv[]) {
    @autoreleasepool {
        NSString *url = @"http://127.0.0.1:8788";
        for (int i = 1; i < argc; i++) {
            if (strcmp(argv[i], "--url") == 0 && i + 1 < argc) {
                url = [NSString stringWithUTF8String:argv[++i]];
            }
        }
        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyAccessory];
        LeftSpeakerBarApp *delegate = [[LeftSpeakerBarApp alloc] initWithBaseURL:url];
        app.delegate = delegate;
        [app run];
    }
    return 0;
}
