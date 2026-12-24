/* Minimal host stand-ins for the VitaSDK and taiHEN declarations the kernel source uses. */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef int SceUID;
typedef unsigned SceSize, SceUInt32, SceUInt;
typedef struct { int st_mode; } SceIoStat;
typedef struct { unsigned size, attr, paddr; } SceKernelAllocMemBlockKernelOpt;
typedef struct { size_t size; SceUID modid; } tai_module_info_t;
typedef uintptr_t tai_hook_ref_t;
struct _tai_hook_user { uintptr_t next; void *func; void *old; };

/* Same call chain as taiHEN's macro: a null hook reference is dereferenced. */
#define TAI_CONTINUE(type, hook, ...) ({ \
    struct _tai_hook_user *cur_ = (struct _tai_hook_user *)(hook); \
    struct _tai_hook_user *next_ = (struct _tai_hook_user *)cur_->next; \
    next_ == NULL ? ((type(*)())cur_->old)(__VA_ARGS__) : ((type(*)())next_->func)(__VA_ARGS__); \
})

#define TAI_ANY_LIBRARY 0xFFFFFFFFu
#define KERNEL_PID 0x10005
#define SCE_KERNEL_ALLOC_MEMBLOCK_ATTR_HAS_PADDR 2
#define SCE_KERNEL_MEMBLOCK_TYPE_KERNEL_IO_SO_RW 1
#define SCE_KERNEL_START_SUCCESS 0
#define SCE_KERNEL_START_FAILED 2
#define SCE_KERNEL_STOP_SUCCESS 0
#define SCE_KERNEL_STOP_FAIL 1
#define SCE_S_ISDIR(mode) (mode)
#define SCE_O_WRONLY 1
#define SCE_O_CREAT 2
#define SCE_O_APPEND 4
#define ENTER_SYSCALL(state) ((state) = 0)
#define EXIT_SYSCALL(state) ((void)(state))

int ksceDisplayGetPrimaryHead(void);
int ksceDisplayWaitVblankStart(void);
SceUID ksceKernelAllocMemBlock(const char *, int, unsigned, void *);
int ksceKernelGetMemBlockBase(SceUID, void **);
int ksceKernelFreeMemBlock(SceUID);
int ksceIoGetstat(const char *, SceIoStat *);
SceUID ksceIoOpen(const char *, int, int);
int ksceIoWrite(int, const void *, unsigned);
int ksceIoClose(int);
int ksceKernelDelayThread(int);
int ksceKernelSysrootGetSystemSwVersion(void);
void *ksceKernelSysrootGetKblParam(void);
SceUID ksceKernelCreateThread(const char *, void *, int, int, int, int, void *);
int ksceKernelStartThread(SceUID, int, void *);
int ksceKernelDeleteThread(SceUID);
int ksceKernelWaitThreadEnd(SceUID, int *, SceUInt *);
int taiGetModuleInfoForKernel(int, const char *, tai_module_info_t *);
SceUID taiInjectDataForKernel(int, int, int, unsigned, const void *, unsigned);
int taiInjectReleaseForKernel(SceUID);
SceUID taiHookFunctionExportForKernel(int, tai_hook_ref_t *, const char *, unsigned, unsigned, const void *);
int taiHookReleaseForKernel(SceUID, tai_hook_ref_t);
