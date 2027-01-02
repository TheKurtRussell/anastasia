#pragma once
#include <stdarg.h>
#include <sys/stat.h>
#include "esp_err.h"
#define ESP_VFS_FLAG_DEFAULT 1
typedef struct { int flags;
  union { int (*open_p)(void *, const char *, int, int); int (*open)(const char *, int, int); };
  union { int (*close_p)(void *, int); int (*close)(int); };
  union { int (*ioctl_p)(void *, int, int, va_list); int (*ioctl)(int, int, va_list); };
  union { int (*fcntl_p)(void *, int, int, int); int (*fcntl)(int, int, int); };
  union { int (*fstat_p)(void *, int, struct stat *); int (*fstat)(int, struct stat *); }; } esp_vfs_t;
