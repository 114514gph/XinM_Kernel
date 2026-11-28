/*
 * XinM_Kernel - string routines
 */
#ifndef XINM_STRING_H
#define XINM_STRING_H

#include "types.h"

void  *memset(void *p, int c, size_t n);
void  *memcpy(void *dst, const void *src, size_t n);
void  *memmove(void *dst, const void *src, size_t n);
int    memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
int    strcmp(const char *a, const char *b);
int    strncmp(const char *a, const char *b, size_t n);
char  *strcpy(char *dst, const char *src);
char  *strncpy(char *dst, const char *src, size_t n);
char  *strchr(const char *s, int c);
char  *strrchr(const char *s, int c);
char  *strstr(const char *h, const char *n);
long   strtol(const char *s, char **end, int base);
u64    strtoull(const char *s, char **end, int base);
char  *strdup(const char *s);
int    sprintf(char *buf, const char *fmt, ...);

#endif
