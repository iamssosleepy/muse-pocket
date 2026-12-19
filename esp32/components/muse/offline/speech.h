#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
bool tw_start(const char *text);
int tw_read(int16_t *out,size_t count);
void tw_stop(void);
void tw_status(void);
void tw_test(void);
#ifdef __cplusplus
}
#endif
