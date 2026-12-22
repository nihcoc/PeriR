# SPDX-License-Identifier: GPL-2.0
# PeriR PCIe kernel module.
#   make                     build against the running kernel (/lib/modules/$(uname -r)/build)
#   make KDIR=/path/to/tree  build against another configured kernel tree (e.g. the CM4's);
#                            add ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- to cross-compile
#   make clean
# The generated register header (include/perir_regs.h) comes from scripts/gen_registers.py.
#
# Kbuild cannot handle spaces in the module directory (M=), and the PeriR checkout may live in a
# path with spaces (".../Master Prompt/"). Newer Kbuild (6.18) resolves symlinks to the real path,
# so the sources are copied into a build directory without spaces (BUILDDIR, default
# /tmp/perir_pcie-build-$(USER)) and the finished perir_pcie.ko is copied back here.
KDIR     ?= /lib/modules/$(shell uname -r)/build
BUILDDIR ?= /tmp/perir_pcie-build-$(USER)

all: stage
	$(MAKE) -C $(KDIR) M=$(BUILDDIR) modules
	cp $(BUILDDIR)/perir_pcie.ko .

clean: stage
	$(MAKE) -C $(KDIR) M=$(BUILDDIR) clean
	rm -f perir_pcie.ko

# copies only changed files, so Kbuild rebuilds only what changed
stage:
	@if [ -L "$(BUILDDIR)" ]; then echo "$(BUILDDIR) is a symlink; remove it" >&2; exit 1; fi
	mkdir -p $(BUILDDIR)/include
	cp -u "$(CURDIR)"/Kbuild "$(CURDIR)"/perir_pcie.c $(BUILDDIR)/
	cp -u "$(CURDIR)"/include/perir_uapi.h "$(CURDIR)"/include/perir_regs.h $(BUILDDIR)/include/

.PHONY: all clean stage
