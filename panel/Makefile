# SVXConnect-PIOS — wf-panel-pi widget.
# SPDX-License-Identifier: MIT
#
#   make            build libsvxconnect.so
#   make install    install the plugin + metadata (needs the wf-panel-pi-dev,
#                    libgtkmm-3.0-dev packages)
#   make clean
#
# Enable it afterwards by adding `svxconnect` to widgets_left or widgets_right
# in ~/.config/wf-panel-pi/wf-panel-pi.ini, then restart the panel.

PLUGIN := svxconnect
CXX    ?= g++

# wf-panel-pi provides the plugin API headers (-I/usr/include/wf-panel-pi);
# gtkmm/giomm the widget toolkit. We do NOT link against the panel — its symbols
# resolve when it dlopen()s us.
PKG_CFLAGS := $(shell pkg-config --cflags wf-panel-pi gtkmm-3.0 giomm-2.4)
PKG_LIBS   := $(shell pkg-config --libs gtkmm-3.0 giomm-2.4)

CXXFLAGS ?= -O2 -g -std=c++17 -Wall -Wextra -Wno-unused-parameter
CXXFLAGS += -fPIC $(PKG_CFLAGS) \
            -DGETTEXT_PACKAGE=\"svxconnect-panel\" -DPLUGIN_NAME=\"$(PLUGIN)\"

TRIPLET   := $(shell $(CXX) -dumpmachine)
PLUGINDIR ?= /usr/lib/$(TRIPLET)/wf-panel-pi
METADIR   ?= /usr/share/wf-panel-pi/metadata

SO := lib$(PLUGIN).so

.PHONY: all install uninstall clean
all: $(SO)

$(SO): $(PLUGIN).cpp
	$(CXX) $(CXXFLAGS) -shared -o $@ $< $(PKG_LIBS)

install: $(SO)
	install -d $(DESTDIR)$(PLUGINDIR) $(DESTDIR)$(METADIR)
	install -m 0644 $(SO) $(DESTDIR)$(PLUGINDIR)/
	install -m 0644 $(PLUGIN).xml $(DESTDIR)$(METADIR)/
	@echo "Installed $(SO) -> $(PLUGINDIR)"
	@echo "Enable it: add 'svxconnect' to widgets_right in ~/.config/wf-panel-pi/wf-panel-pi.ini, then restart the panel."

uninstall:
	rm -f $(DESTDIR)$(PLUGINDIR)/$(SO) $(DESTDIR)$(METADIR)/$(PLUGIN).xml

clean:
	rm -f $(SO)
