#
# This is a project Makefile. It is assumed the directory this Makefile resides in is a
# project subdirectory.
#

PROJECT_NAME := McLighting
# Pass only a validated value into the SDK, even while it generates makefiles.
override PROJECT_VER := $(or $(shell awk 'NR == 1 { sub(/\r$$/, ""); version = $$0 } \
  END { if (NR == 1 && length(version) <= 31 && version ~ /^[0-9]+\.[0-9]+\.[0-9]+$$/) print version }' \
  "$(CURDIR)/version.txt"),invalid)
EXTRA_COMPONENT_DIRS := user_components

include $(IDF_PATH)/make/project.mk

.PHONY: release-sdk-plan
release-sdk-plan: all
	@printf '%s\n' 'RELEASE_FLASH $(ESPTOOL_WRITE_FLASH_OPTIONS)' \
	  'RELEASE_IMAGES $(ESPTOOL_ALL_FLASH_ARGS)' \
	  'RELEASE_REQUIRED $(BOOTLOADER_BIN) $(PARTITION_TABLE_BIN) $(APP_BIN)' \
	  'RELEASE_VERSION $(PROJECT_VER)' 'RELEASE_SIZE $(CONFIG_SPI_FLASH_SIZE)' \
	  'RELEASE_PHY $(if $(CONFIG_ESP_PHY_INIT_DATA_IN_PARTITION),yes,no)'

# Keep the SDK image name for flash targets and export a dated OTA image.
FIRMWARE_DATE := $(shell date +%Y-%m-%d)
FIRMWARE_RELEASE_BIN := $(BUILD_DIR_BASE)/$(PROJECT_NAME)-$(PROJECT_VER)-$(FIRMWARE_DATE).bin

.PHONY: firmware-release-bin
all_binaries app: firmware-release-bin
firmware-release-bin: $(APP_BIN) check-firmware-version
	@cp -f "$(APP_BIN)" "$(FIRMWARE_RELEASE_BIN).tmp" && \
	  mv -f "$(FIRMWARE_RELEASE_BIN).tmp" "$(FIRMWARE_RELEASE_BIN)"
	@printf 'Firmware: %s\n' "$(FIRMWARE_RELEASE_BIN)"

# The SDK calls make_prepare before building application components.
make_prepare: check-httpd-sdk-patch check-firmware-version

.PHONY: check-firmware-version
check-firmware-version:
	@if [ '$(PROJECT_VER)' = invalid ]; then \
		printf '%s\n' 'Set version.txt to MAJOR.MINOR.PATCH (at most 31 bytes).' >&2; exit 1; \
	fi
	@if [ -n '$(filter y,$(CONFIG_APP_PROJECT_VER_FROM_CONFIG) $(CONFIG_APP_EXCLUDE_PROJECT_VER_VAR))' ]; then \
		printf '%s\n' 'Disable CONFIG_APP_PROJECT_VER_FROM_CONFIG and CONFIG_APP_EXCLUDE_PROJECT_VER_VAR to use version.txt.' >&2; exit 1; \
	fi

.PHONY: check-httpd-sdk-patch
check-httpd-sdk-patch:
	@if ! git -C "$(IDF_PATH)" apply --reverse --check "$(CURDIR)/sdk_patches/esp8266-v3.4-httpd-lifecycle.patch"; then \
		printf '%s\n' 'Apply sdk_patches/esp8266-v3.4-httpd-lifecycle.patch to the isolated SDK. See docs/DEVELOPMENT.md.' >&2; \
		exit 1; \
	fi
	@if ! git -C "$(IDF_PATH)" apply --reverse --check "$(CURDIR)/sdk_patches/esp8266-v3.4-httpd-uri-oom.patch"; then \
		printf '%s\n' 'McLighting requires the HTTPD URI OOM patch in ESP8266 RTOS SDK v3.4.' \
		  'Apply sdk_patches/esp8266-v3.4-httpd-uri-oom.patch to an isolated SDK checkout and rebuild with IDF_PATH pointing to it.' \
		  'See docs/DEVELOPMENT.md for commands.' >&2; \
		exit 1; \
	fi
