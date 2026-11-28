#ifndef RECOMP_SHADER_TEXT_H
#define RECOMP_SHADER_TEXT_H
/* Bounded append into caller-owned shader text. A return >= capacity marks
 * failure and is sticky across later appends. Truncation keeps a terminator;
 * callers must discard the entire shader on failure. No owned storage. */
#include <stddef.h>
#include <stdio.h>
#include <stdarg.h>
static inline size_t recomp_shader_append(char *text,size_t capacity,size_t used,const char *format,...) {
    if(!text || !format || used>=capacity)return capacity;
    va_list args;va_start(args,format);
    int n=vsnprintf(text+used,capacity-used,format,args);
    va_end(args);
    if(n<0 || (size_t)n>=capacity-used)return capacity;
    return used+(size_t)n;
}
#endif
