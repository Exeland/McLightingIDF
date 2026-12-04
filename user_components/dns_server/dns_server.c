/*
Copyright (c) 2019 Tony Pottier
Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:
The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.
THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
@file dns_server.c
@author Tony Pottier
@brief Defines an extremely basic DNS server for captive portal functionality.
It's basically a DNS hijack that replies to the esp's address no matter which
request is sent to it.
Contains the freeRTOS task for the DNS server that processes the requests.
@see https://idyl.io
@see https://github.com/tonyp7/esp32-wifi-manager
*/

#include <lwip/sockets.h>
#include <string.h>
#include <stdint.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/event_groups.h>
#include <esp_system.h>
#include <esp_wifi.h>
#include <esp_event.h>
#include <esp_log.h>
#include <esp_err.h>
#include <nvs_flash.h>
#include <lwip/err.h>
#include <lwip/sockets.h>
#include <lwip/sys.h>
#include <lwip/netdb.h>
#include <lwip/dns.h>

#include "../wifi_manager/wifi_manager.h"
#include "dns_server.h"
#include "dns_response.h"

static const char TAG[] = "dns_server";
static TaskHandle_t task_dns_server = NULL;
int socket_fd;

void dns_server_start()
{
  if (task_dns_server == NULL)
  {
    xTaskCreate(&dns_server, "dns_server", 3072, NULL, CONFIG_WIFI_MANAGER_TASK_PRIORITY - 1, &task_dns_server);
  }
}

void dns_server_stop()
{
  if (task_dns_server)
  {
    vTaskDelete(task_dns_server);
    close(socket_fd);
    task_dns_server = NULL;
  }
}

void dns_server(void *pvParameters)
{
  struct sockaddr_in ra;

  /* Set redirection DNS hijack to the access point IP */
  ip4_addr_t ip_resolved = {0};
  inet_pton(AF_INET, CONFIG_DEFAULT_AP_IP, &ip_resolved);

  /* Create UDP socket */
  socket_fd = socket(AF_INET, SOCK_DGRAM, 0);
  if (socket_fd < 0)
  {
    ESP_LOGE(TAG, "Failed to create socket");
    exit(0);
  }

  /* Bind to port 53 (typical DNS Server port) */
  tcpip_adapter_ip_info_t ip;
  wifi_manager_get_esp_ip_info_sta(&ip);
  ra.sin_family = AF_INET;
  ra.sin_addr.s_addr = ip.ip.addr;
  ra.sin_port = htons(53);
  if (bind(socket_fd, (struct sockaddr *)&ra, sizeof(struct sockaddr_in)) == -1)
  {
    ESP_LOGE(TAG, "Failed to bind to 53/udp");
    close(socket_fd);
    exit(1);
  }

  /* An extra receive byte distinguishes a full supported request from truncation. */
  uint8_t data[DNS_QUERY_MAX_SIZE + 1];
  uint8_t response[DNS_ANSWER_MAX_SIZE];
  ESP_LOGI(TAG, "DNS Server listening on 53/udp");

  for (;;)
  {
    struct sockaddr_in client;
    socklen_t client_len = sizeof(client);
    int length = recvfrom(socket_fd, data, sizeof(data), 0,
                          (struct sockaddr *)&client, &client_len);
    if (length > 0) {
      size_t response_len = dns_build_response(data, (size_t)length, ip_resolved.addr,
                                               response, sizeof(response));
      if (response_len != 0) {
        int err = sendto(socket_fd, response, response_len, 0,
                         (struct sockaddr *)&client, client_len);
        if (err < 0)
          ESP_LOGE(TAG, "UDP sendto failed: %d", err);
      }
    }

    taskYIELD(); /* allows the freeRTOS scheduler to take over if needed. DNS daemon should not be taxing on the system */
  }
  close(socket_fd);

  vTaskDelete(NULL);
}
