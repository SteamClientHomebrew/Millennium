#pragma once
#include <sys/types.h>

// Also reports apps that are already running.
void watch_app_lifecycle(const char* bundle_id, void (*on_launch)(pid_t pid), void (*on_exit)(void));

int write_agent_plist(const char* path, const char* label, const char* program);
