.PHONY: sophia check-sophia check-sophia-sdk clean-sophia
sophia: bemenu-renderer-sophia.so bemenu-sophia

SOPHIA_SDK = vendor/sophia-desktop-sdk/source
SOPHIA_SDK_LIBS = .artifacts/desktop-sdk/libsophia-desktop.a .artifacts/desktop-sdk/libsophia-9p.a
SOPHIA_SDK_INPUTS = $(wildcard $(SOPHIA_SDK)/src/*.h $(SOPHIA_SDK)/src/*.c $(SOPHIA_SDK)/src/nine_p/*.[ch] $(SOPHIA_SDK)/src/launch_auth/*.[ch] $(SOPHIA_SDK)/src/shell_files/*.[ch] $(SOPHIA_SDK)/src/shell_session/*.[ch] $(SOPHIA_SDK)/src/native_session/*.[ch])
$(SOPHIA_SDK_LIBS) &: $(SOPHIA_SDK_INPUTS) $(SOPHIA_SDK)/GNUmakefile
	$(MAKE) -C $(SOPHIA_SDK) WITH_IPC=0 BUILD=$(CURDIR)/.artifacts/desktop-sdk CFLAGS='-O2 -g -fPIC' $(addprefix $(CURDIR)/,$(SOPHIA_SDK_LIBS))

SOPHIA_FILE_ADAPTER = $(wildcard lib/renderers/sophia/files*.c)
SOPHIA_SOURCES = lib/renderers/sophia/view.c lib/renderers/sophia/catalog.c lib/renderers/sophia/input.c lib/renderers/sophia/raster.c $(SOPHIA_SDK_LIBS)
SOPHIA_HEADERS = lib/renderers/sophia/view.h lib/renderers/sophia/catalog.h lib/renderers/sophia/input.h lib/renderers/sophia/raster.h lib/renderers/cairo_renderer.h $(wildcard $(SOPHIA_SDK)/src/*.h)
SOPHIA_LIBS = $(shell $(PKG_CONFIG) --libs cairo pangocairo fontconfig) -lm
SOPHIA_INCLUDES = -I$(SOPHIA_SDK)/src $(shell $(PKG_CONFIG) --cflags cairo pangocairo fontconfig)

bemenu-renderer-sophia.so: private override CPPFLAGS += $(SOPHIA_INCLUDES)
bemenu-renderer-sophia.so: lib/renderers/sophia/sophia.c $(SOPHIA_SOURCES) $(SOPHIA_HEADERS) scripts/sophia.mk VERSION .git/index util.a | libbemenu.so
	$(LINK.c) -shared -fPIC -Wl,-z,defs $(filter %.c %.a,$^) $(SOPHIA_LIBS) -L. -lbemenu -o $@

.artifacts/sophia-raster-test: private override CPPFLAGS += $(SOPHIA_INCLUDES)
.artifacts/sophia-raster-test: tests/sophia/raster.c $(SOPHIA_SOURCES) $(SOPHIA_HEADERS) util.a | libbemenu.so
	mkdir -p .artifacts
	$(LINK.c) $(filter %.c %.a,$^) $(SOPHIA_LIBS) -L. -lbemenu -o $@

.artifacts/sophia-catalog-menu-test: private override LDFLAGS += -Wl,--wrap=malloc -Wl,--wrap=calloc
.artifacts/sophia-catalog-menu-test: private override CPPFLAGS += $(SOPHIA_INCLUDES)
.artifacts/sophia-catalog-menu-test: tests/sophia/catalog.c $(SOPHIA_SOURCES) $(SOPHIA_HEADERS) util.a | libbemenu.so
	mkdir -p .artifacts
	$(LINK.c) $(filter %.c %.a,$^) $(SOPHIA_LIBS) -L. -lbemenu -o $@

.artifacts/sophia-fonts-test: private override CPPFLAGS += $(SOPHIA_INCLUDES)
.artifacts/sophia-fonts-test: tests/sophia/fonts.c lib/renderers/sophia/fonts.c lib/renderers/sophia/fonts.h
	mkdir -p .artifacts
	$(LINK.c) $(filter %.c,$^) $(SOPHIA_LIBS) -o $@

# The unit fixture supplies ss outcomes. Keep the real ns and file codec, and
# real 9P and launch helpers link, but the supplied ss peer refuses authenticated
# handoff: these unit cases do not stand in for a successful afid exchange.
.artifacts/sophia-files-test: private override CPPFLAGS += $(SOPHIA_INCLUDES)
.artifacts/sophia-files-test: tests/sophia/files.c tests/sophia/files_peer.c $(SOPHIA_FILE_ADAPTER) $(wildcard lib/renderers/sophia/files*.h) $(SOPHIA_SOURCES) $(SOPHIA_HEADERS) util.a | libbemenu.so
	mkdir -p .artifacts
	$(LINK.c) -UNDEBUG $(filter %.c %.a,$^) $(SOPHIA_LIBS) -L. -lbemenu -o $@

check-sophia-sdk: $(SOPHIA_SDK_LIBS)
	$(MAKE) -C $(SOPHIA_SDK) WITH_IPC=0 BUILD=$(CURDIR)/.artifacts/desktop-sdk CFLAGS='-O2 -g -fPIC' check

.artifacts/sophia-launcher-test: tests/sophia/launcher.c
	mkdir -p .artifacts
	$(LINK.c) $< -o $@

SOPHIA_PRIVATE_CLIENTS = .artifacts/sophia-private-client .artifacts/sophia-private-r7
.artifacts/sophia-private-r7: private override CPPFLAGS += -DBM_SOPHIA_PRIVATE_TEST_R7
SOPHIA_PRIVATE_SOURCES = $(addprefix lib/renderers/sophia/,files_login.c files_objects.c files_allocation.c catalog.c)
$(SOPHIA_PRIVATE_CLIENTS): private override CPPFLAGS += -I$(SOPHIA_SDK)/src
$(SOPHIA_PRIVATE_CLIENTS): tests/sophia/private.c $(SOPHIA_PRIVATE_SOURCES) $(wildcard lib/renderers/sophia/*.h) $(SOPHIA_SDK_LIBS) util.a | libbemenu.so
	$(LINK.c) $(filter %.c %.a,$^) -L. -lbemenu -o $@

check-sophia: sophia check-sophia-sdk .artifacts/sophia-files-test .artifacts/sophia-fonts-test .artifacts/sophia-catalog-menu-test .artifacts/sophia-raster-test .artifacts/sophia-font-gate .artifacts/sophia-launcher-test $(SOPHIA_PRIVATE_CLIENTS)
	env LD_LIBRARY_PATH=$(CURDIR) .artifacts/sophia-catalog-menu-test
	env LD_LIBRARY_PATH=$(CURDIR) .artifacts/sophia-files-test
	python3 scripts/check-sophia-vendor.py
	python3 -B tests/sophia/vendor.py
	python3 scripts/check-sophia-layout.py
	.artifacts/sophia-launcher-test
	env -u PROBE_ROLE_FD -u SOPHIA_LAUNCH_AUTH_FD LD_LIBRARY_PATH=$(CURDIR) .artifacts/sophia-private-client; test $$? = 2
	env -u PROBE_ROLE_FD -u SOPHIA_LAUNCH_AUTH_FD LD_LIBRARY_PATH=$(CURDIR) .artifacts/sophia-private-r7; test $$? = 2
	python3 -B tests/sophia/executable.py
	.artifacts/sophia-fonts-test
	env -u DISPLAY -u WAYLAND_DISPLAY -u WAYLAND_SOCKET BEMENU_BACKEND=sophia BEMENU_RENDERER=$(CURDIR)/bemenu-renderer-sophia.so LD_LIBRARY_PATH=$(CURDIR) .artifacts/sophia-raster-test

clean: clean-sophia
clean-sophia:
	$(MAKE) -C $(SOPHIA_SDK) WITH_IPC=0 BUILD=$(CURDIR)/.artifacts/desktop-sdk clean
	rm -f bemenu-sophia-pull bemenu-sophia bemenu-renderer-sophia.so .artifacts/sophia-files-test .artifacts/sophia-fonts-test .artifacts/sophia-catalog-menu-test .artifacts/sophia-raster-test .artifacts/sophia-font-gate .artifacts/sophia-launcher-test $(SOPHIA_PRIVATE_CLIENTS)

# Dedicated persistent native client. The protected launcher exposes this
# executable, not its build directory or a sibling private shared library.
.artifacts/sophia-font-gate: tests/sophia/font_gate.c
.artifacts/sophia-font-gate: private override LDFLAGS += -Wl,--wrap=bm_sophia_fonts_new -Wl,--wrap=ppoll
bemenu-sophia .artifacts/sophia-font-gate: private override CPPFLAGS += $(SOPHIA_INCLUDES) -pthread
bemenu-sophia .artifacts/sophia-font-gate: lib/renderers/sophia/main.c lib/renderers/sophia/fonts.c lib/renderers/sophia/fonts.h $(SOPHIA_FILE_ADAPTER) $(wildcard lib/renderers/sophia/files*.h) $(SOPHIA_SOURCES) $(SOPHIA_HEADERS) lib/bemenu.h lib/internal.h $(BEMENU_CORE) scripts/sophia.mk
	$(LINK.c) $(filter %.c %.a,$^) $(SOPHIA_LIBS) -ldl -o $@

# Explicit private build. The SDK snapshot must include the matching launcher
# adapter; the ordinary pinned backend and its build directory stay separate.
PULL_SDK ?= $(SOPHIA_SDK)
PULL_LIBS = .artifacts/launcher-sdk/libsophia-desktop.a .artifacts/launcher-sdk/libsophia-9p.a
.PHONY: launcher-sdk
launcher-sdk:
	$(MAKE) -C "$(PULL_SDK)" WITH_IPC=0 LAUNCHER_PULL=1 BUILD=$(CURDIR)/.artifacts/launcher-sdk $(addprefix $(CURDIR)/,$(PULL_LIBS))

bemenu-sophia-pull: private override CPPFLAGS += -I$(PULL_SDK)/src $(filter-out -I$(SOPHIA_SDK)/src,$(SOPHIA_INCLUDES)) -pthread -DSOPHIA_LAUNCHER_PULL
bemenu-sophia-pull: launcher-sdk lib/renderers/sophia/main.c lib/renderers/sophia/fonts.c $(SOPHIA_FILE_ADAPTER) $(filter %.c,$(SOPHIA_SOURCES)) $(BEMENU_CORE)
	$(LINK.c) $(filter %.c %.a,$^) $(PULL_LIBS) $(SOPHIA_LIBS) -ldl -o $@

.PHONY: check-bemenu-pull
check-bemenu-pull: bemenu-sophia-pull
	$(MAKE) -C "$(PULL_SDK)" WITH_IPC=0 LAUNCHER_PULL=1 BUILD=$(CURDIR)/.artifacts/launcher-sdk check-launcher-pull
	python3 -B tests/sophia/pull.py
