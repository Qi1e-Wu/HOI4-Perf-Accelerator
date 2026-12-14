#import <AppKit/AppKit.h>
#import <ServiceManagement/ServiceManagement.h>
#include "reader.hpp"

#include <cstdio>
#include <memory>
#include <sys/resource.h>

using namespace hoi4::warmup;

static NSString* loginState() {
    switch (SMAppService.mainAppService.status) {
    case SMAppServiceStatusEnabled:
        return @"enabled";
    case SMAppServiceStatusRequiresApproval:
        return @"requires-approval";
    case SMAppServiceStatusNotRegistered:
        return @"disabled";
    default:
        return @"not-found";
    }
}

static NSDictionary* report(const Result& result) {
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    return @{
        @"reason" : @(result.reason.c_str()),
        @"finishedAt" : @(NSDate.date.timeIntervalSince1970),
        @"files" : @(result.files),
        @"readBytes" : @(result.bytes),
        @"pageBytes" : @(result.page_bytes),
        @"elapsedSeconds" : @(result.seconds),
        @"peakRSS" : @(usage.ru_maxrss),
        @"workshopMods" : @(result.mods),
        @"skippedMods" : @(result.skipped_mods),
        @"playsetReadable" : @(result.playset_readable),
        @"errors" : @(result.errors)
    };
}

static NSDictionary* lastBootReport() {
    const auto boot = last_boot(default_paths());
    if (!boot.startup_ms) return @{};
    return @{
        @"startedAt" : @(boot.unix_seconds),
        @"startupMs" : @(boot.startup_ms),
        @"activeMods" : @(boot.mods),
        @"runtimeModLoaded" : @(boot.loaded),
        @"runtimeMapMarker" : @(boot.map_marker)
    };
}

static void printJson(NSDictionary* data) {
    NSData* bytes = [NSJSONSerialization dataWithJSONObject:data
                                                    options:NSJSONWritingPrettyPrinted
                                                      error:nil];
    std::fwrite(bytes.bytes, 1, bytes.length, stdout);
    std::puts("");
}

@interface Warmup : NSObject <NSApplicationDelegate, NSMenuDelegate>
@end

@implementation Warmup {
    NSStatusItem* _item;
    NSMenuItem* _state;
    NSMenuItem* _last;
    NSMenuItem* _startup;
    NSMenuItem* _runtime;
    NSMenuItem* _login;
    NSMenuItem* _pause;
    NSMenuItem* _manual;
    dispatch_queue_t _queue;
    dispatch_source_t _pressure;
    BOOL _underPressure;
    Session _session;
    Paths _paths;
    std::shared_ptr<std::atomic_bool> _cancel;
}

- (NSMenuItem*)add:(NSString*)label action:(SEL)action {
    NSMenuItem* entry = [_item.menu addItemWithTitle:label action:action keyEquivalent:@""];
    entry.target = self;
    return entry;
}

- (void)refresh {
    _item.button.title = _session.paused ? @"HOI4 Ⅱ" : _cancel ? @"HOI4 ↓" : @"HOI4";
    _state.title = _session.paused  ? @"已暂停"
                   : _underPressure ? @"内存压力较高，暂停预热"
                   : _cancel        ? @"正在预热游戏资源…"
                                    : @"就绪 · 等待 HOI4 启动";
    _item.button.toolTip = _state.title;
    _pause.title = _session.paused ? @"恢复自动预热" : @"暂停自动预热";
    _manual.enabled = !_session.paused && !_underPressure && !_cancel;
    _login.state = SMAppService.mainAppService.status == SMAppServiceStatusEnabled
                       ? NSControlStateValueOn
                       : NSControlStateValueOff;
    _login.title = SMAppService.mainAppService.status == SMAppServiceStatusRequiresApproval
                       ? @"允许登录时启动（打开系统设置）"
                       : @"登录时启动";
}

- (void)menuNeedsUpdate:(NSMenu*)menu {
    [self refresh];
    const auto boot = last_boot(_paths);
    _runtime.hidden = !boot.startup_ms;
    if (!boot.startup_ms) {
        _startup.title = @"默认目录 · 暂无完整启动记录";
        return;
    }
    auto* stamp = [NSDate dateWithTimeIntervalSince1970:boot.unix_seconds];
    auto* when = [NSDateFormatter localizedStringFromDate:stamp
                                               dateStyle:NSDateFormatterShortStyle
                                               timeStyle:NSDateFormatterShortStyle];
    _startup.title = [NSString stringWithFormat:@"默认目录 %@ · 启动 %.2f 秒 · %u 个模组", when,
                                               boot.startup_ms / 1000.0, boot.mods];
    _runtime.title = !boot.loaded     ? @"地图图标优化 · 未加载"
                     : boot.map_marker ? @"地图图标优化 · 已加载，已记录开局"
                                       : @"地图图标优化 · 已加载，未见开局记录";
}

- (void)toggleLogin:(id)sender {
    auto* service = SMAppService.mainAppService;
    if (service.status == SMAppServiceStatusRequiresApproval) {
        [SMAppService openSystemSettingsLoginItems];
        return;
    }
    NSError* error = nil;
    if (service.status == SMAppServiceStatusEnabled)
        [service unregisterAndReturnError:&error];
    else
        [service registerAndReturnError:&error];
    if (error) _last.title = error.localizedDescription;
    [NSUserDefaults.standardUserDefaults setObject:error.localizedDescription ?: @"" forKey:@"loginError"];
    [self refresh];
}

- (void)togglePause:(id)sender {
    _session.paused = !_session.paused;
    [NSUserDefaults.standardUserDefaults setBool:_session.paused forKey:@"paused"];
    if (_session.paused && _cancel) _cancel->store(true);
    [self refresh];
}

- (void)warm:(id)sender {
    if (_session.paused || _underPressure) return;
    if (_cancel) _cancel->store(true);
    const auto cancel = std::make_shared<std::atomic_bool>(false);
    _cancel = cancel;
    [self refresh];
    const Paths paths = _paths;
    NSString* trigger = [sender isKindOfClass:NSRunningApplication.class] ? @"game" : @"manual";
    dispatch_async(_queue, ^{
      const auto r = read_assets(paths, *cancel);
      NSMutableDictionary* info = [report(r) mutableCopy];
      info[@"trigger"] = trigger;
      dispatch_async(dispatch_get_main_queue(), ^{
        if (self->_cancel != cancel) return;
        self->_cancel.reset();
        [NSUserDefaults.standardUserDefaults setObject:info forKey:@"lastRun"];
        [self showResult:info];
        [self refresh];
      });
    });
}

- (void)showResult:(NSDictionary*)info {
    if (!info) return;
    NSDictionary* reasons = @{
        @"complete" : @"完成",
        @"timeout" : @"到时停止",
        @"budget" : @"达到预算",
        @"file limit" : @"达到文件数上限",
        @"cancelled" : @"已停止",
        @"game not found" : @"未找到游戏"
    };
    NSString* status = reasons[info[@"reason"]] ?: @"读取失败";
    NSString* label = [NSString
        stringWithFormat:@"%@%@", [info[@"trigger"] isEqual:@"game"] ? @"自动" : @"手动", status];
    _last.title = [NSString
        stringWithFormat:@"%@ · %.0f MiB · %.2f 秒 · %@", label,
                         [info[@"readBytes"] doubleValue] / MiB,
                         [info[@"elapsedSeconds"] doubleValue],
                         [info[@"playsetReadable"] boolValue]
                             ? [NSString stringWithFormat:@"%@ 个模组", info[@"workshopMods"]]
                             : @"未读取到模组列表"];
}

- (void)consider:(NSRunningApplication*)app launch:(BOOL)launch {
    if (app.terminated || ![app.executableURL.lastPathComponent isEqualToString:@"hoi4"]) return;
    const auto* executable = app.executableURL.fileSystemRepresentation;
    if (executable && _session.enter(_paths, executable, app.processIdentifier,
                                     launch ? 0 : -app.launchDate.timeIntervalSinceNow))
        [self warm:app];
}

- (void)gameEvent:(NSNotification*)note {
    NSRunningApplication* app = note.userInfo[NSWorkspaceApplicationKey];
    if ([note.name isEqualToString:NSWorkspaceDidTerminateApplicationNotification]) {
        if (_session.leave(app.processIdentifier) && _cancel) _cancel->store(true);
    } else {
        [self consider:app
                launch:![note.name isEqualToString:NSWorkspaceDidActivateApplicationNotification]];
    }
}

- (void)applicationDidFinishLaunching:(NSNotification*)note {
    _paths = default_paths();
    _session.paused = [NSUserDefaults.standardUserDefaults boolForKey:@"paused"];
    _item = [NSStatusBar.systemStatusBar statusItemWithLength:NSVariableStatusItemLength];
    _item.menu = [NSMenu new];
    _item.menu.autoenablesItems = NO;
    _item.menu.delegate = self;
    _state = [self add:@"HOI4" action:NULL];
    _state.enabled = NO;
    _last = [self add:@"尚未预热" action:NULL];
    _last.enabled = NO;
    _startup = [self add:@"默认目录 · 读取启动记录" action:NULL];
    _startup.enabled = NO;
    _runtime = [self add:@"地图图标优化" action:NULL];
    _runtime.enabled = NO;
    [self showResult:[NSUserDefaults.standardUserDefaults dictionaryForKey:@"lastRun"]];
    [_item.menu addItem:NSMenuItem.separatorItem];
    _manual = [self add:@"立即预热一次" action:@selector(warm:)];
    _pause = [self add:@"暂停自动预热" action:@selector(togglePause:)];
    _login = [self add:@"登录时启动" action:@selector(toggleLogin:)];
    [_item.menu addItem:NSMenuItem.separatorItem];
    [self add:@"退出 HOI4 预热助手" action:@selector(quit:)];
    _queue = dispatch_queue_create("hoi4.warmup", dispatch_queue_attr_make_with_qos_class(
                                                      DISPATCH_QUEUE_SERIAL, QOS_CLASS_UTILITY, 0));
    _pressure =
        dispatch_source_create(DISPATCH_SOURCE_TYPE_MEMORYPRESSURE, 0,
                               DISPATCH_MEMORYPRESSURE_WARN | DISPATCH_MEMORYPRESSURE_CRITICAL |
                                   DISPATCH_MEMORYPRESSURE_NORMAL,
                               dispatch_get_main_queue());
    __weak Warmup* weakSelf = self;
    dispatch_source_set_event_handler(_pressure, ^{
      Warmup* app = weakSelf;
      if (!app) return;
      app->_underPressure =
          (dispatch_source_get_data(app->_pressure) &
           (DISPATCH_MEMORYPRESSURE_WARN | DISPATCH_MEMORYPRESSURE_CRITICAL)) != 0;
      if (app->_underPressure && app->_cancel) app->_cancel->store(true);
      [app refresh];
    });
    dispatch_resume(_pressure);
    auto* ws = NSWorkspace.sharedWorkspace;
    for (NSNotificationName name in @[
             NSWorkspaceWillLaunchApplicationNotification,
             NSWorkspaceDidLaunchApplicationNotification,
             NSWorkspaceDidActivateApplicationNotification,
             NSWorkspaceDidTerminateApplicationNotification
         ])
        [ws.notificationCenter addObserver:self
                                  selector:@selector(gameEvent:)
                                      name:name
                                    object:nil];
    for (NSRunningApplication* app in ws.runningApplications) [self consider:app launch:NO];
    const auto status = SMAppService.mainAppService.status;
    if ([NSProcessInfo.processInfo.arguments containsObject:@"--enable-login"] &&
        (status == SMAppServiceStatusNotRegistered || status == SMAppServiceStatusNotFound))
        [self toggleLogin:nil];
    [NSUserDefaults.standardUserDefaults setObject:loginState() forKey:@"loginAtLaunch"];
    if ([NSProcessInfo.processInfo.arguments containsObject:@"--test-run"] && !_cancel)
        [self warm:nil];
    [self refresh];
}

- (void)quit:(id)sender {
    if (_cancel) _cancel->store(true);
    [NSApp terminate:nil];
}
@end

int main(int argc, const char** argv) {
    @autoreleasepool {
        if (argc == 2 && !strcmp(argv[1], "--warm-once")) {
            auto result = read_assets(default_paths(), std::atomic_bool{false});
            printJson(report(result));
            return result.files ? 0 : 1;
        }
        if (argc == 2 && !strcmp(argv[1], "--status")) {
            auto* defaults = NSUserDefaults.standardUserDefaults;
            printJson(@{
                @"lastDefaultBoot" : lastBootReport(),
                @"login" : loginState(),
                @"loginAtLaunch" : [defaults stringForKey:@"loginAtLaunch"] ?: @"",
                @"loginError" : [defaults stringForKey:@"loginError"] ?: @"",
                @"paused" : @([defaults boolForKey:@"paused"]),
                @"lastRun" : [defaults dictionaryForKey:@"lastRun"] ?: @{}
            });
            return 0;
        }
        NSApplication* app = NSApplication.sharedApplication;
        __attribute__((objc_precise_lifetime)) Warmup* delegate = [Warmup new];
        app.delegate = delegate;
        [app run];
    }
}
