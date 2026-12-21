#pragma once
/*
 * ZenoxOS user-space library (zxlib): a small freestanding subset.
 * Linked statically into every application; no host libc is used.
 */
#include <stddef.h>
#include <stdarg.h>
#include "zx.h"

/* string.c */
size_t strlen(const char *s);
int    strcmp(const char *a, const char *b);
int    strncmp(const char *a, const char *b, size_t n);
char  *strcpy(char *dst, const char *src);
char  *strncpy(char *dst, const char *src, size_t n);
char  *strcat(char *dst, const char *src);
char  *strchr(const char *s, int c);
int    memcmp(const void *a, const void *b, size_t n);
void  *memcpy(void *dst, const void *src, size_t n);
void  *memmove(void *dst, const void *src, size_t n);
void  *memset(void *dst, int c, size_t n);

/* malloc.c - bounded heap inside the application's own address space */
void  *malloc(size_t size);
void  *calloc(size_t count, size_t size);
void  *realloc(void *ptr, size_t size);
void   free(void *ptr);
size_t zx_heap_used(void);
size_t zx_heap_peak(void);
size_t zx_heap_size(void);

/* stdlib.c */
char  *itoa(long value, char *buf, int base);
char  *utoa(unsigned long value, char *buf, int base);
int    atoi(const char *s);
long   strtol(const char *s, char **end, int base);

/* printf.c */
int  printf(const char *fmt, ...);
int  snprintf(char *buf, size_t size, const char *fmt, ...);
int  vsnprintf(char *buf, size_t size, const char *fmt, va_list ap);
void puts(const char *s);
void putchar(char c);

/* main() is provided by the application; crt.c enters it from the kernel
 * startup block. */
int main(int argc, char **argv, char **envp);
