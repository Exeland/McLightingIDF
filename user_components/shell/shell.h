/*
 * @FilePath: shell.h
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-01
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */

#ifndef USER_COMPONENTS_SHELL_SHELL_H_
#define USER_COMPONENTS_SHELL_SHELL_H_

#include <stdbool.h>
#include <stddef.h>
#include "freertos/FreeRTOS.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SHELL_MAX_ARGUMENTS 5
#define TERMINATE_CMD NULL

/* True means accepted/executed, not merely recognized. */
typedef bool (*term_cmd_t)(int argc, char *argv[], char *out, size_t out_sz);

typedef struct
{
    const char *cmnd;
    term_cmd_t func;
} shell_Command;

/* Task context only. Callers must serialize command execution using
 * lock_shell/unlock_shell. shell_req does not acquire the mutex. Not recursive. */
bool lock_shell(TickType_t ticks_to_wait);
void unlock_shell(void);
/* line must be writable and NUL-terminated; tokenization modifies it.
 * For no output, pass NULL, 0. Output is cleared on failure. */
bool shell_req(char *line, char *out_data, size_t out_data_sz);
bool shell_init(void);

#ifdef __cplusplus
}
#endif
#endif
