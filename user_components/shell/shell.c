/*
 * @FilePath: shell.c
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-01
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "shell.h"
#include "shell_cmd.h"

typedef enum
{
    TOKEN_END,
    TOKEN_OK,
    TOKEN_INVALID
} token_result_t;

/* Keep legacy handle symbol; lifetime is the application's lifetime. */
SemaphoreHandle_t shell_mutex = NULL;
static TaskHandle_t shell_owner = NULL;

static bool is_space(char c)
{
    return c == ' ' || c == '\t';
}

/* In-place tokenizer: quoted arguments may contain spaces and be empty.
 * No escapes are interpreted (URL decoding belongs to the HTTP layer). */
static token_result_t next_token(char **cursor, char **token)
{
    char *p = *cursor;
    while (is_space(*p))
        ++p;
    if (*p == '\0')
    {
        *cursor = p;
        return TOKEN_END;
    }
    if (*p == '"')
    {
        *token = ++p;
        while (*p && *p != '"')
            ++p;
        if (*p != '"' || (p[1] && !is_space(p[1])))
            return TOKEN_INVALID;
        *p++ = '\0';
    }
    else
    {
        *token = p;
        while (*p && !is_space(*p))
        {
            if (*p == '"')
                return TOKEN_INVALID;
            ++p;
        }
        if (*p)
            *p++ = '\0';
    }
    *cursor = p;
    return TOKEN_OK;
}

bool shell_init(void)
{
    taskENTER_CRITICAL();
    bool ready = shell_mutex != NULL;
    taskEXIT_CRITICAL();
    if (ready)
        return true;

    SemaphoreHandle_t candidate = xSemaphoreCreateMutex();
    taskENTER_CRITICAL();
    if (!shell_mutex && candidate)
    {
        shell_mutex = candidate;
        candidate = NULL;
    }
    ready = shell_mutex != NULL;
    taskEXIT_CRITICAL();
    if (candidate)
        vSemaphoreDelete(candidate);
    return ready;
}

bool lock_shell(TickType_t ticks_to_wait)
{
    TaskHandle_t current = xTaskGetCurrentTaskHandle();
    taskENTER_CRITICAL();
    SemaphoreHandle_t mutex = shell_mutex;
    bool allowed = current && mutex && shell_owner != current;
    taskEXIT_CRITICAL();
    if (!allowed || xSemaphoreTake(mutex, ticks_to_wait) != pdTRUE)
        return false;
    taskENTER_CRITICAL();
    shell_owner = current;
    taskEXIT_CRITICAL();
    return true;
}

void unlock_shell(void)
{
    TaskHandle_t current = xTaskGetCurrentTaskHandle();
    taskENTER_CRITICAL();
    SemaphoreHandle_t mutex = shell_mutex;
    if (!current || !mutex || shell_owner != current)
    {
        taskEXIT_CRITICAL();
        return;
    }
    shell_owner = NULL;
    taskEXIT_CRITICAL();
    if (xSemaphoreGive(mutex) != pdTRUE)
    {
        taskENTER_CRITICAL();
        shell_owner = current;
        taskEXIT_CRITICAL();
    }
}

bool shell_req(char *line, char *out_data, size_t out_data_sz)
{
    if (out_data && out_data_sz)
        out_data[0] = '\0';
    if (!line || ((out_data == NULL) != (out_data_sz == 0)))
        return false;

    char *cursor = line;
    char *cmd;
    char *args[SHELL_MAX_ARGUMENTS + 1];
    int argc = 0;
    if (next_token(&cursor, &cmd) != TOKEN_OK || !*cmd)
        return false;
    for (;;)
    {
        char *arg;
        token_result_t result = next_token(&cursor, &arg);
        if (result == TOKEN_END)
            break;
        if (result != TOKEN_OK || argc >= SHELL_MAX_ARGUMENTS)
            return false;
        args[argc++] = arg;
    }
    args[argc] = NULL;
    for (const shell_Command *entry = shell_local_commands; entry->cmnd; ++entry)
    {
        if (strcmp(entry->cmnd, cmd) == 0)
        {
            bool ok = entry->func && entry->func(argc, args, out_data, out_data_sz);
            if (!ok && out_data)
                out_data[0] = '\0';
            return ok;
        }
    }
    return false;
}
