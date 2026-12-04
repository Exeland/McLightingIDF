#
# This is a project Makefile. It is assumed the directory this Makefile resides in is a
# project subdirectory.
#

PROJECT_NAME := McLighting
PROJECT_VER := 1
EXTRA_COMPONENT_DIRS := user_components

include $(IDF_PATH)/make/project.mk

# The SDK calls make_prepare before building application components.
make_prepare: check-httpd-sdk-patch

.PHONY: check-httpd-sdk-patch
check-httpd-sdk-patch:
	@if ! git -C "$(IDF_PATH)" apply --reverse --check "$(CURDIR)/sdk_patches/esp8266-v3.4-httpd-uri-oom.patch"; then \
		printf '%s\n' 'McLighting requires the HTTPD URI OOM patch in ESP8266 RTOS SDK v3.4.' \
		  'Apply sdk_patches/esp8266-v3.4-httpd-uri-oom.patch to an isolated SDK checkout and rebuild with IDF_PATH pointing to it.' \
		  'See MEMORY-001A-FIX_REPORT.md for commands.' >&2; \
		exit 1; \
	fi
