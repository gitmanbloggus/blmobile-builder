# Repo-root convenience wrapper. Real logic lives in builder/Makefile.
# Preserves: make defconfig BOARD=<codename>
%:
	$(MAKE) -C builder $*
