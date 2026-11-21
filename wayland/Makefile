# Qt3 on Wayland prototype: builds libqt-wl.so from the QWS-derived
# platform sources plus the shared Qt sources.  Not part of configure:
#   make -f wayland/Makefile BUILD=/path/to/builddir MOC=/path/to/moc -j8
SRCROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/..)
BUILD   ?= $(SRCROOT)/wayland/build
MOC     ?= moc
WLSCAN  ?= wayland-scanner
CXX     ?= g++
CC      ?= gcc

PKGS       := wayland-client wayland-cursor xkbcommon freetype2 fontconfig
PKG_CFLAGS := $(shell pkg-config --cflags $(PKGS))
PKG_LIBS   := $(shell pkg-config --libs $(PKGS))

PROTOS  := xdg-shell xdg-decoration-unstable-v1 cursor-shape-v1 tablet-v2 \
           primary-selection-unstable-v1 xdg-activation-v1
PROTO_C := $(PROTOS:%=$(BUILD)/proto/%-protocol.c)
PROTO_H := $(PROTOS:%=$(BUILD)/proto/%-client-protocol.h)

SRCS := $(shell cat $(SRCROOT)/wayland/sources-shared.txt $(SRCROOT)/wayland/sources-platform.txt) \
        kernel/qwindowsystem_wayland.cpp
OBJS := $(SRCS:%.cpp=$(BUILD)/obj/%.o) $(BUILD)/obj/qconfig.o \
        $(PROTOS:%=$(BUILD)/obj/proto/%-protocol.o)

# moc: every header with Q_OBJECT in the compiled directories, and the
# sources that include their own .moc
MOCDIRS := kernel tools widgets dialogs styles iconview workspace network canvas table xml codecs
MOCEXCL := _x11|_win|_mac|qmotif|qcde|qsgi|qgl|qsql|qcompact|qwindowsystem_qws|qcopchannel|qsoundqss|qwssocket|qdirectpainter|qinterlace|qpocketpc|qwindowsxp|qaquastyle|qmacstyle|qkbd|qmouse|qsound|qkeyboard_qws|qeventloop_x11
MOCHDRS := $(shell cd $(SRCROOT)/src && grep -l "Q_OBJECT" $(addsuffix /*.h,$(MOCDIRS)) 2>/dev/null | grep -vE "$(MOCEXCL)")
MOCSRCS := $(shell cd $(SRCROOT)/src && grep -lE "^.include \"[a-z_0-9]+\.moc\"" $(SRCS) 2>/dev/null)
MOCOBJS := $(foreach h,$(MOCHDRS),$(BUILD)/obj/moc/moc_$(notdir $(h:.h=.o)))
MOCINC  := $(foreach s,$(MOCSRCS),$(BUILD)/moc/$(notdir $(s:.cpp=.moc)))

DEFS := -DQWS -DQT_WAYLAND -DQT_SHARED -DQT_THREAD_SUPPORT -D_REENTRANT -DQT_NO_DEBUG \
        -D_LARGEFILE_SOURCE -D_FILE_OFFSET_BITS=64 -DQT_BUILTIN_GIF_READER=1
INCS := -I$(SRCROOT)/wayland/gen -I$(SRCROOT)/mkspecs/linux-g++ -I$(SRCROOT)/include \
        -I$(SRCROOT)/include/private -I$(SRCROOT)/src/kernel -I$(BUILD)/moc -I$(BUILD)/proto $(PKG_CFLAGS)
OPT  ?= -O1
CXXFLAGS := -pipe -fPIC $(OPT) -w -fpermissive -fno-strict-aliasing -MMD -MP $(DEFS) $(INCS)

LIB := $(BUILD)/lib/libqt-wl.so.3

all: $(LIB)

$(LIB): $(OBJS) $(MOCOBJS)
	@mkdir -p $(dir $@)
	$(CXX) -shared -Wl,-soname,libqt-wl.so.3 -o $@ $^ $(PKG_LIBS) -lpng -lz -lpthread -ldl
	ln -sf libqt-wl.so.3 $(BUILD)/lib/libqt-wl.so

$(BUILD)/proto/%-client-protocol.h: $(SRCROOT)/wayland/protocols/%.xml
	@mkdir -p $(dir $@)
	$(WLSCAN) client-header $< $@
$(BUILD)/proto/%-protocol.c: $(SRCROOT)/wayland/protocols/%.xml
	@mkdir -p $(dir $@)
	$(WLSCAN) private-code $< $@
$(BUILD)/obj/proto/%.o: $(BUILD)/proto/%.c $(PROTO_H)
	@mkdir -p $(dir $@)
	$(CC) -fPIC -O1 -c $< -o $@

$(BUILD)/obj/%.o: $(SRCROOT)/src/%.cpp $(PROTO_H) | $(MOCINC)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@
$(BUILD)/obj/qconfig.o: $(SRCROOT)/wayland/gen/qconfig.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

define MOCHDR_RULE
$(BUILD)/moc/moc_$(notdir $(1:.h=.cpp)): $(SRCROOT)/src/$(1)
	@mkdir -p $$(dir $$@)
	$(MOC) $$< -o $$@
endef
$(foreach h,$(MOCHDRS),$(eval $(call MOCHDR_RULE,$(h))))
define MOCSRC_RULE
$(BUILD)/moc/$(notdir $(1:.cpp=.moc)): $(SRCROOT)/src/$(1)
	@mkdir -p $$(dir $$@)
	$(MOC) $$< -o $$@
endef
$(foreach s,$(MOCSRCS),$(eval $(call MOCSRC_RULE,$(s))))
$(BUILD)/obj/moc/%.o: $(BUILD)/moc/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

moc: $(foreach h,$(MOCHDRS),$(BUILD)/moc/moc_$(notdir $(h:.h=.cpp))) $(MOCINC)

.PHONY: all moc
.PRECIOUS: $(BUILD)/proto/% $(BUILD)/moc/%
-include $(OBJS:.o=.d) $(MOCOBJS:.o=.d)

# The test program
TEST := $(BUILD)/bin/wltest
$(BUILD)/moc/moc_wltest.cpp: $(SRCROOT)/wayland/test/wltest.h
	@mkdir -p $(dir $@)
	$(MOC) $< -o $@
$(TEST): $(SRCROOT)/wayland/test/wltest.cpp $(BUILD)/moc/moc_wltest.cpp $(LIB)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -I$(SRCROOT)/wayland/test -o $@ $(SRCROOT)/wayland/test/wltest.cpp \
	    $(BUILD)/moc/moc_wltest.cpp -L$(BUILD)/lib -lqt-wl -Wl,-rpath,'$$ORIGIN/../lib' -Wl,--no-undefined
test: $(TEST)
.PHONY: test
