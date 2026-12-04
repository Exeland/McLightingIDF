/*
 * @FilePath: ota_http_updater.c
 * @Description: All rights to copy, modify, distribute, and reproduce this software are reserved by Exeland (K. V. Nikitin).
 * @Author: Exeland (K. V. Nikitin)
 * @Date: 2026-12-01
 * @Copyright: Copyright (c) 2026 Exeland (K. V. Nikitin). All rights reserved.
 * @Contact: exeland86@gmail.com
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "sdkconfig.h"
#include "esp_ota_ops.h"
#include "esp_image_format.h"
#include "esp_partition.h"
#include "ota_http_updater.h"
#include "../mqtt_control/mqtt_service.h"
#include "../../main/led_animator.h"

#define OTA_FIRST_SEGMENT_OFFSET (sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t))
#define OTA_HEADER_SIZE (OTA_FIRST_SEGMENT_OFFSET + sizeof(esp_app_desc_t))
#define OTA_MIN_IMAGE_SIZE (((OTA_HEADER_SIZE + 1U) + 15U) & ~(size_t)15U)

static const char TAG[] = "ota updater";

typedef struct
{
  const esp_partition_t *partition;
  const esp_partition_t *running;
  esp_ota_handle_t handle;
  bool handle_open;
  size_t expected;
  size_t received;
  size_t header_used;
  uint8_t header[OTA_HEADER_SIZE];
  char project_name[sizeof(((esp_app_desc_t *)0)->project_name)];
} ota_session_t;

static ota_session_t session;
static TaskHandle_t owner;
/* Once activation is attempted, do not erase another slot until reboot,
 * even if the SDK returns an error (metadata may have changed). */
static bool activation_locked;
static bool animator_suspended;

static bool owns_session(void)
{
  TaskHandle_t current = xTaskGetCurrentTaskHandle();
  bool result;
  taskENTER_CRITICAL();
  result = owner != NULL && owner == current;
  taskEXIT_CRITICAL();
  return result;
}

static void release_session(bool lock_activation, bool reboot_pending)
{
  memset(&session, 0, sizeof(session));
  taskENTER_CRITICAL();
  if (lock_activation)
    activation_locked = true;
  if (animator_suspended && !reboot_pending)
    led_animator_suspend_output(false);
  animator_suspended = false;
  owner = NULL;
  taskEXIT_CRITICAL();
  if (!reboot_pending) mqtt_service_pause(false);
}

/* SDK v3.4 has no esp_ota_abort(). esp_ota_end() frees the handle even
 * when validation fails. Never select a partition on the abort path. */
static void discard_session(void)
{
  if (session.handle_open)
  {
    esp_err_t err = esp_ota_end(session.handle);
    session.handle_open = false;
    if (err != ESP_OK)
      ESP_LOGD(TAG, "Discarded OTA handle: %s", esp_err_to_name(err));
  }
  release_session(false, false);
}

static esp_err_t fail_session(esp_err_t err)
{
  ESP_LOGE(TAG, "OTA session failed: %s", esp_err_to_name(err));
  discard_session();
  return err;
}

static bool same_partition(const esp_partition_t *a, const esp_partition_t *b)
{
  return a != NULL && b != NULL && a->address == b->address;
}

/* Require the known running slot to be the selected boot slot. A mismatch
 * can mean a pending reboot or fallback from a damaged image. Fail closed. */
static bool boot_matches_running(void)
{
  return same_partition(esp_ota_get_running_partition(), session.running) &&
         same_partition(esp_ota_get_boot_partition(), session.running);
}

void CheckOTAUpdate(void)
{
  const esp_partition_t *running = esp_ota_get_running_partition();
  const esp_partition_t *boot = esp_ota_get_boot_partition();
  if (running == NULL || boot == NULL)
  {
    ESP_LOGW(TAG, "Boot partition information unavailable");
    return;
  }
  ESP_LOGI(TAG, "Running at 0x%08lx, boot at 0x%08lx",
           (unsigned long)running->address, (unsigned long)boot->address);
  if (!same_partition(running, boot))
    ESP_LOGW(TAG, "Boot/running mismatch; OTA disabled until resolved");
}

esp_err_t ota_http_updater_start(size_t image_size)
{
#if !(defined(CONFIG_APP_UPDATE_CHECK_APP_SUM) && CONFIG_APP_UPDATE_CHECK_APP_SUM) && \
    !(defined(CONFIG_APP_UPDATE_CHECK_APP_HASH) && CONFIG_APP_UPDATE_CHECK_APP_HASH)
  /* SDK v3.4 can be built with both integrity checks disabled. Do not
   * activate images on that configuration. Enable at least checksum. */
  (void)image_size;
  ESP_LOGE(TAG, "Enable APP_UPDATE_CHECK_APP_SUM or APP_UPDATE_CHECK_APP_HASH");
  return ESP_ERR_NOT_SUPPORTED;
#endif
  TaskHandle_t current = xTaskGetCurrentTaskHandle();
  if (current == NULL)
    return ESP_ERR_INVALID_STATE;
  taskENTER_CRITICAL();
  if (owner != NULL || activation_locked)
  {
    taskEXIT_CRITICAL();
    return ESP_ERR_INVALID_STATE;
  }
  owner = current;
  taskEXIT_CRITICAL();

  if (image_size < OTA_MIN_IMAGE_SIZE)
    return fail_session(ESP_ERR_INVALID_SIZE);
  session.running = esp_ota_get_running_partition();
  if (session.running == NULL || !boot_matches_running())
    return fail_session(ESP_ERR_INVALID_STATE);
  session.partition = esp_ota_get_next_update_partition(session.running);
  if (session.partition == NULL)
    return fail_session(ESP_ERR_NOT_FOUND);
  if (session.partition->type != ESP_PARTITION_TYPE_APP ||
      session.partition->subtype < ESP_PARTITION_SUBTYPE_APP_OTA_0 ||
      session.partition->subtype >= ESP_PARTITION_SUBTYPE_APP_OTA_MAX ||
      same_partition(session.partition, session.running))
    return fail_session(ESP_ERR_OTA_PARTITION_CONFLICT);
  if (image_size > session.partition->size)
    return fail_session(ESP_ERR_INVALID_SIZE);

  const esp_app_desc_t *app = esp_ota_get_app_description();
  if (app == NULL)
    return fail_session(ESP_ERR_OTA_VALIDATE_FAILED);
  esp_app_desc_t running_desc;
  memcpy(&running_desc, app, sizeof(running_desc));
  if (running_desc.magic_word != ESP_APP_DESC_MAGIC_WORD ||
      running_desc.project_name[0] == '\0' ||
      memchr(running_desc.project_name, '\0', sizeof(running_desc.project_name)) == NULL)
    return fail_session(ESP_ERR_OTA_VALIDATE_FAILED);
  memcpy(session.project_name, running_desc.project_name, sizeof(session.project_name));
  session.expected = image_size;
  mqtt_service_pause(true);
  taskENTER_CRITICAL();
  led_animator_suspend_output(true);
  animator_suspended = true;
  taskEXIT_CRITICAL();
  ESP_LOGI(TAG, "Receiving %u bytes for slot at 0x%08lx",
           (unsigned)image_size, (unsigned long)session.partition->address);
  return ESP_OK;
}

static bool matches_project(const esp_app_desc_t *desc)
{
  return desc->magic_word == ESP_APP_DESC_MAGIC_WORD &&
         memchr(desc->project_name, '\0', sizeof(desc->project_name)) != NULL &&
         strcmp(desc->project_name, session.project_name) == 0;
}

static esp_err_t validate_header(void)
{
  esp_image_header_t image;
  esp_image_segment_header_t segment;
  memcpy(&image, session.header, sizeof(image));
  memcpy(&segment, session.header + sizeof(image), sizeof(segment));
  if (image.magic != ESP_IMAGE_HEADER_MAGIC || image.segment_count == 0 ||
      image.segment_count > ESP_IMAGE_MAX_SEGMENTS ||
      segment.data_len > session.expected - OTA_FIRST_SEGMENT_OFFSET)
    return ESP_ERR_OTA_VALIDATE_FAILED;

#ifndef CONFIG_ESP8266_BOOT_COPY_APP
  /* Mirror the SDK v3.4 entry-address check before erasing a first-MiB slot. */
  const uint32_t first_mib = 0x100000;
  const uint32_t flash_base = 0x40200010;
  const uint32_t slot = session.partition->address;
  if (slot < first_mib && session.partition->size <= first_mib - slot &&
      (image.entry_addr <= flash_base + slot ||
       image.entry_addr >= flash_base + slot + session.partition->size))
    return ESP_ERR_OTA_VALIDATE_FAILED;
#endif

  if (segment.data_len >= sizeof(esp_app_desc_t))
  {
    /* Check early when the descriptor is already in the buffered prefix. */
    esp_app_desc_t desc;
    memcpy(&desc, session.header + OTA_FIRST_SEGMENT_OFFSET, sizeof(desc));
    if (desc.magic_word == ESP_APP_DESC_MAGIC_WORD)
      return matches_project(&desc) ? ESP_OK : ESP_ERR_OTA_VALIDATE_FAILED;
  }
  if (image.segment_count == 1)
    return ESP_ERR_OTA_VALIDATE_FAILED;
  return ESP_OK;
}

esp_err_t ota_http_updater_write(const void *data, size_t size)
{
  if (!owns_session())
    return ESP_ERR_INVALID_STATE;
  if (data == NULL || size == 0)
    return fail_session(ESP_ERR_INVALID_ARG);
  if (size > session.expected - session.received)
    return fail_session(ESP_ERR_INVALID_SIZE);

  const uint8_t *p = data;
  size_t left = size;
  esp_err_t err;
  if (!session.handle_open)
  {
    size_t take = OTA_HEADER_SIZE - session.header_used;
    if (take > left)
      take = left;
    memcpy(session.header + session.header_used, p, take);
    session.header_used += take;
    p += take;
    left -= take;
    if (session.header[0] != ESP_IMAGE_HEADER_MAGIC)
      return fail_session(ESP_ERR_OTA_VALIDATE_FAILED);
    if (session.header_used < OTA_HEADER_SIZE)
    {
      session.received += size;
      return ESP_OK;
    }
    err = validate_header();
    if (err != ESP_OK)
      return fail_session(err);
    if (!boot_matches_running())
      return fail_session(ESP_ERR_INVALID_STATE);
    /* v3.4 over-rounds exact sector lengths. Full inactive-slot erase also
     * removes stale image tails. No flash write before header validation. */
    err = esp_ota_begin(session.partition, OTA_SIZE_UNKNOWN, &session.handle);
    if (err != ESP_OK)
      return fail_session(err);
    session.handle_open = true;
    err = esp_ota_write(session.handle, session.header, OTA_HEADER_SIZE);
    if (err != ESP_OK)
      return fail_session(err);
  }
  if (left != 0)
  {
    err = esp_ota_write(session.handle, p, left);
    if (err != ESP_OK)
      return fail_session(err);
  }
  session.received += size;
  return ESP_OK;
}

/* Check the image's declared segment boundaries against the actual upload,
 * not the erased partition size. SDK end() remains responsible for image
 * checksum/hash/entry validation according to sdkconfig. Extra trailers
 * are allowed (e.g. hash/signature/padding); they are not authenticated here. */
static esp_err_t check_image_extent(void)
{
  esp_image_header_t image;
  memcpy(&image, session.header, sizeof(image));
  size_t offset = sizeof(image);
  size_t descriptor_offset = 0;
  for (unsigned i = 0; i < image.segment_count; ++i)
  {
    esp_image_segment_header_t segment;
    if (sizeof(segment) > session.expected - offset)
      return ESP_ERR_OTA_VALIDATE_FAILED;
    esp_err_t err = esp_partition_read(session.partition, offset, &segment, sizeof(segment));
    if (err != ESP_OK)
      return err;
    offset += sizeof(segment);
    if (segment.data_len > session.expected - offset)
      return ESP_ERR_OTA_VALIDATE_FAILED;
    /* SDK v3.4 Make images start with flash.text and put the descriptor
     * at the start of flash.rodata, usually the second image segment. */
    if (i < 2 && descriptor_offset == 0 && segment.data_len >= sizeof(uint32_t))
    {
      uint32_t magic;
      err = esp_partition_read(session.partition, offset, &magic, sizeof(magic));
      if (err != ESP_OK)
        return err;
      if (magic == ESP_APP_DESC_MAGIC_WORD)
      {
        if (segment.data_len < sizeof(esp_app_desc_t))
          return ESP_ERR_OTA_VALIDATE_FAILED;
        descriptor_offset = offset;
      }
    }
    offset += segment.data_len;
  }
  /* ESP8266 image checksum occupies the last byte of a padded 16-byte block. */
  size_t tail = 16U - (offset & 15U);
#if defined(CONFIG_APP_UPDATE_CHECK_APP_HASH) && CONFIG_APP_UPDATE_CHECK_APP_HASH
  tail += 32U;
#endif
  if (tail > session.expected - offset || descriptor_offset == 0)
    return ESP_ERR_OTA_VALIDATE_FAILED;

  esp_app_desc_t desc;
  esp_err_t err = esp_partition_read(session.partition, descriptor_offset, &desc, sizeof(desc));
  if (err != ESP_OK)
    return err;
  if (!matches_project(&desc))
    return ESP_ERR_OTA_VALIDATE_FAILED;
  ESP_LOGI(TAG, "Accepted project %.*s, version %.*s",
           (int)sizeof(desc.project_name), desc.project_name,
           (int)sizeof(desc.version), desc.version);
  return ESP_OK;
}

esp_err_t ota_http_updater_finish(void)
{
  if (!owns_session())
    return ESP_ERR_INVALID_STATE;
  if (!session.handle_open || session.received != session.expected)
    return fail_session(ESP_ERR_INVALID_SIZE);
  esp_err_t err = check_image_extent();
  if (err != ESP_OK)
    return fail_session(err);
  err = esp_ota_end(session.handle);
  session.handle_open = false;
  if (err != ESP_OK)
    return fail_session(err);
  if (!boot_matches_running())
    return fail_session(ESP_ERR_INVALID_STATE);

  err = esp_ota_set_boot_partition(session.partition);
  if (err == ESP_OK && !same_partition(esp_ota_get_boot_partition(), session.partition))
    err = ESP_ERR_INVALID_STATE;
  /* Even an error may mean partially updated OTA metadata. No automatic
   * reboot and no new OTA transaction until manual recovery/restart. */
  release_session(true, err == ESP_OK);
  if (err != ESP_OK)
    ESP_LOGE(TAG, "Boot selection not confirmed: %s; OTA locked", esp_err_to_name(err));
  else
    ESP_LOGI(TAG, "OTA boot selection confirmed");
  return err;
}

esp_err_t ota_http_updater_abort(void)
{
  if (!owns_session())
    return ESP_ERR_INVALID_STATE;
  discard_session();
  return ESP_OK;
}
