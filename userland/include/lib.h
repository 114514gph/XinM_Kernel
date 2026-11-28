#ifndef XINM_USER_LIB_H
#define XINM_USER_LIB_H

#include "usys.h"

size_t strlen(const char *s);
void puts(const char *s);
void putc(char c);
void puthex(unsigned long long v);
void puthexn(unsigned long long v, int digits);
void putdec(unsigned long long v);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t n);
int strcasecmp(const char *a, const char *b);
char *strcpy(char *d, const char *s);
char *strncpy(char *d, const char *s, size_t n);
char *strcat(char *d, const char *s);
char *strncat(char *d, const char *s, size_t n);
char *strchr(const char *s, int c);
char *strrchr(const char *s, int c);
void *memcpy(void *d, const void *s, size_t n);
void *memset(void *p, int c, size_t n);
int memcmp(const void *a, const void *b, size_t n);
int atoi(const char *s);
int isdigit(int c);
int isspace(int c);
char tolower_c(char c);

#endif
