#
# "main" pseudo-component makefile.
#
# (Uses default behaviour of compiling all source files in directory, adding 'include' to include path.)

COMPONENT_DEPENDS = json

COMPONENT_EXTRA_CLEAN += firmware_git.h firmware_git.h.tmp
json_maker.o: firmware_git.h
json_maker.o: CPPFLAGS += -I.

.PHONY: firmware_git_refresh
firmware_git.h: firmware_git_refresh
	@revision=unknown; \
	if [ -e "$(PROJECT_PATH)/.git" ] && \
	   hash=$$(git -C "$(PROJECT_PATH)" rev-parse --short=7 HEAD 2>/dev/null) && \
	   changes=$$(git -C "$(PROJECT_PATH)" status --porcelain --untracked-files=normal 2>/dev/null); then \
		revision="$$hash"; \
		if [ -n "$$changes" ]; then revision="$$revision-dirty"; fi; \
	fi; \
	definition="#define FIRMWARE_GIT_REVISION \"$$revision\""; \
	if [ ! -f $@ ] || [ "$$(cat $@)" != "$$definition" ]; then \
		printf '%s\n' "$$definition" > $@.tmp && mv -f $@.tmp $@; \
	fi

