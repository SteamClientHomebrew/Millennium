#import <AppKit/AppKit.h>

#include "native.h"

void watch_app_lifecycle(const char* bundle_id, void (*on_launch)(pid_t pid), void (*on_exit)(void))
{
    @autoreleasepool {
        NSString* wanted = @(bundle_id);
        for (NSRunningApplication* app in [NSRunningApplication runningApplicationsWithBundleIdentifier:wanted]) {
            on_launch(app.processIdentifier);
        }
        [NSWorkspace.sharedWorkspace.notificationCenter addObserverForName:NSWorkspaceDidLaunchApplicationNotification
                                                                    object:nil
                                                                     queue:nil
                                                                usingBlock:^(NSNotification* note) {
                                                                    NSRunningApplication* app = note.userInfo[NSWorkspaceApplicationKey];
                                                                    if ([app.bundleIdentifier isEqualToString:wanted]) on_launch(app.processIdentifier);
                                                                }];
        [NSWorkspace.sharedWorkspace.notificationCenter addObserverForName:NSWorkspaceDidTerminateApplicationNotification
                                                                    object:nil
                                                                     queue:nil
                                                                usingBlock:^(NSNotification* note) {
                                                                    NSRunningApplication* app = note.userInfo[NSWorkspaceApplicationKey];
                                                                    if ([app.bundleIdentifier isEqualToString:wanted]) on_exit();
                                                                }];
    }
    CFRunLoopRun();
}

int write_agent_plist(const char* path, const char* label, const char* program)
{
    @autoreleasepool {
        NSDictionary* plist = @{
            @"Label" : @(label),
            @"ProgramArguments" : @[ @(program), @"watch" ],
            @"RunAtLoad" : @YES,
            @"KeepAlive" : @YES,
            @"LimitLoadToSessionType" : @"Aqua",
        };
        NSData* data = [NSPropertyListSerialization dataWithPropertyList:plist format:NSPropertyListXMLFormat_v1_0 options:0 error:nil];
        return [data writeToFile:@(path) options:NSDataWritingAtomic error:nil] ? 0 : -1;
    }
}
