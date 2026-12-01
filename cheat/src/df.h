/*
 * df.h - minimal Darwin/iOS declarations so the overlay builds without an SDK.
 * Everything is resolved at load time (dylib is linked with -undefined dynamic_lookup).
 */
#ifndef DF_H
#define DF_H

#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>

#define NULL ((void *)0)
#define KO_EXPORT __attribute__((visibility("default")))

/* ---------- basic libc ---------- */
extern void *malloc(size_t);
extern void *calloc(size_t, size_t);
extern void *realloc(void *, size_t);
extern void free(void *);
extern void *memcpy(void *, const void *, size_t);
extern void *memset(void *, int, size_t);
extern int memcmp(const void *, const void *, size_t);
extern size_t strlen(const char *);
extern int strcmp(const char *, const char *);
extern int strncmp(const char *, const char *, size_t);
extern char *strcpy(char *, const char *);
extern char *strncpy(char *, const char *, size_t);
extern int snprintf(char *, size_t, const char *, ...);
extern int vsnprintf(char *, size_t, const char *, va_list);
extern int printf(const char *, ...);
extern void abort(void) __attribute__((noreturn));

typedef struct _ko_file FILE;
/* ---------- interpose 対象 ---------- */
extern int stat(const char *, void *);
extern int lstat(const char *, void *);
extern int fstatat(int, const char *, void *, int);
extern int access(const char *, int);
extern int openat(int, const char *, int, int);
extern long pread(int, void *, size_t, long long);
extern FILE *fopen(const char *, const char *);
extern size_t fread(void *, size_t, size_t, FILE *);
extern void *readdir(void *);
extern int dladdr(const void *, void *);
extern int proc_regionfilename(int, unsigned long long, char *, int);
extern void *CC_MD5(const void *, unsigned, void *);
extern void *CC_SHA1(const void *, unsigned, void *);
extern void *CC_SHA256(const void *, unsigned, void *);
extern void *CC_SHA512(const void *, unsigned, void *);
extern void CCDigest(unsigned, const void *, size_t, void *);

extern FILE *fopen(const char *, const char *);
extern int fclose(FILE *);
extern char *fgets(char *, int, FILE *);
extern int fprintf(FILE *, const char *, ...);
extern int sscanf(const char *, const char *, ...);
extern float cosf(float);
extern float sinf(float);
extern void *NSHomeDirectory(void);

struct timeval {
    long tv_sec;
    int tv_usec;
};
extern int gettimeofday(struct timeval *, void *);

/* ---------- mmap / mprotect ---------- */
extern void *mmap(void *addr, size_t len, int prot, int flags, int fd, long off);
extern int mprotect(void *addr, size_t len, int prot);
extern int mach_vm_protect(unsigned int target_task, unsigned long long address,
                           unsigned long long size, int set_maximum, int new_protection);
extern int mach_vm_remap(unsigned int target_task, unsigned long long *target_address,
                         unsigned long long size, unsigned long long mask, int flags,
                         unsigned int src_task, unsigned long long src_address, int copy,
                         unsigned int *cur_protection, unsigned int *max_protection,
                         int inheritance);
extern unsigned int mach_task_self_;
#define KO_VM_PROT_READ 0x1
#define KO_VM_PROT_WRITE 0x2
#define KO_VM_PROT_EXECUTE 0x4
#define KO_VM_PROT_COPY 0x10
#define PROT_READ   0x1
#define PROT_WRITE  0x2
#define PROT_EXEC   0x4
#define MAP_PRIVATE 0x0002
#define MAP_ANON    0x1000
#define MAP_FAILED  ((void *)-1)

/* ---------- dyld ---------- */
extern uint32_t _dyld_image_count(void);
extern const void *_dyld_get_image_header(uint32_t index);
extern const char *_dyld_get_image_name(uint32_t index);
extern intptr_t _dyld_get_image_vmaddr_slide(uint32_t index);
extern void _dyld_register_func_for_add_image(void (*fn)(const void *, intptr_t));

/* ---------- dlopen ---------- */
extern void *dlopen(const char *path, int mode);
extern void *dlsym(void *handle, const char *sym);
extern char *dlerror(void);
#define RTLD_LAZY   0x1
#define RTLD_NOW    0x2
#define RTLD_GLOBAL 0x8

/* ---------- pthread ---------- */
typedef void *pthread_t;
extern int pthread_create(pthread_t *, void *, void *(*)(void *), void *);
extern int pthread_detach(pthread_t);
extern int pthread_mutex_init(void *, void *);
extern int pthread_mutex_lock(void *);
extern int pthread_mutex_unlock(void *);
struct timespec { long tv_sec; long tv_nsec; };
extern int nanosleep(const struct timespec *, struct timespec *);

/* ---------- objc runtime ---------- */
typedef void *id;
typedef void *SEL;
typedef void *Class;
typedef void *IMP;

extern id objc_msgSend(id, SEL, ...);
extern Class objc_getClass(const char *);
extern SEL sel_registerName(const char *);
extern Class object_getClass(id);
extern const char *object_getClassName(id);
extern const char *class_getName(Class);
extern IMP class_getMethodImplementation(Class, SEL);
extern int class_addMethod(Class, SEL, IMP, const char *);
extern IMP method_setImplementation(void *m, IMP imp);
extern void *class_getInstanceMethod(Class, SEL);
extern void *class_getClassMethod(Class, SEL);
extern Class objc_allocateClassPair(Class, const char *, size_t);
extern void objc_registerClassPair(Class);

typedef signed char BOOL;
#define YES ((BOOL)1)
#define NO ((BOOL)0)
#define nil ((id)0)

/* ---------- CoreGraphics ---------- */
typedef double CGFloat;
typedef struct { CGFloat x, y; } CGPoint;
typedef struct { CGFloat width, height; } CGSize;
typedef struct { CGPoint origin; CGSize size; } CGRect;
typedef uint32_t CGColorRef;
typedef struct CGContext *CGContextRef;
typedef struct CGPath *CGMutablePathRef;
typedef struct CGColorSpace *CGColorSpaceRef;

extern CGRect CGRectMake(CGFloat, CGFloat, CGFloat, CGFloat);
extern void CGContextFillRect(CGContextRef, CGRect);
extern void CGContextSetRGBFillColor(CGContextRef, CGFloat, CGFloat, CGFloat, CGFloat);
extern void CGContextSetRGBStrokeColor(CGContextRef, CGFloat, CGFloat, CGFloat, CGFloat);
extern void CGContextSetLineWidth(CGContextRef, CGFloat);
extern void CGContextStrokeRect(CGContextRef, CGRect);
extern void CGContextMoveToPoint(CGContextRef, CGFloat, CGFloat);
extern void CGContextAddLineToPoint(CGContextRef, CGFloat, CGFloat);
extern void CGContextStrokePath(CGContextRef);
extern void CGContextBeginPath(CGContextRef);
extern void CGContextClosePath(CGContextRef);
extern void CGContextAddRect(CGContextRef, CGRect);
extern void CGContextFillPath(CGContextRef);
extern void CGContextSaveGState(CGContextRef);
extern void CGContextRestoreGState(CGContextRef);
extern void CGContextSetTextMatrix(CGContextRef, void *);
extern void CGContextTranslateCTM(CGContextRef, CGFloat, CGFloat);
extern void CGContextScaleCTM(CGContextRef, CGFloat, CGFloat);
extern void CGContextSelectFont(CGContextRef, const char *, CGFloat, int);
extern void CGContextShowText(CGContextRef, const char *, size_t);
extern void CGContextShowTextAtPoint(CGContextRef, CGFloat, CGFloat, const char *, size_t);
extern void CGContextSetTextDrawingMode(CGContextRef, int);
extern CGColorRef CGColorCreateGenericRGB(CGFloat, CGFloat, CGFloat, CGFloat);
extern void CGColorRelease(CGColorRef);

/* ---------- CoreText ---------- */
extern void *CTFontCreateWithName(void *name, CGFloat size, const void *matrix);
extern void *CFStringCreateWithCString(void *alloc, const char *cstr, uint32_t encoding);
extern void *CFDictionaryCreate(void *alloc, const void **keys, const void **values,
                                long numValues, const void *keyCallBacks,
                                const void *valueCallBacks);
extern const void *kCTFontAttributeName;
extern const void *kCTForegroundColorAttributeName;
extern void *CTLineCreateWithAttributedString(void *attrString);
extern double CTLineGetTypographicBounds(void *line, CGFloat *ascent, CGFloat *descent, CGFloat *leading);
extern void CTLineDraw(void *line, CGContextRef);
extern void CFRelease(void *obj);

#endif
