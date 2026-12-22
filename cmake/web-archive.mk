# Archives the objects of a CSCP based core instead of linking its shared library, without
# touching the makefile used for the device: make -f web-archive.mk CORE_MAKEFILE=... <lib>.a
include $(CORE_MAKEFILE)

%.a: $(OBJS)
	emar rcs $@ $^
