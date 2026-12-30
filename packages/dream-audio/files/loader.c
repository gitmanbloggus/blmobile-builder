/* Minimal loader for libhgl.so (Bionic, ARM EABI, REL relocations).
 * Handles exactly what the step-1 audit found plus R_ARM_ABS32 for safety. */
#include "loader.h"
#include "shim.h"

#include <elf.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

struct hgl_lib {
	uint8_t *base;
	size_t size;
	Elf32_Sym *symtab;
	const char *strtab;
	uint32_t nsyms;
};

static int map_segments(struct hgl_lib *L, const uint8_t *img, size_t len)
{
	const Elf32_Ehdr *eh = (const void *)img;
	if (len < sizeof *eh || memcmp(eh->e_ident, ELFMAG, SELFMAG) ||
	    eh->e_ident[EI_CLASS] != ELFCLASS32 || eh->e_machine != EM_ARM ||
	    eh->e_type != ET_DYN) {
		fprintf(stderr, "hgl: not an ARM32 shared object\n");
		return -1;
	}
	const Elf32_Phdr *ph = (const void *)(img + eh->e_phoff);
	uint32_t hi = 0;
	for (int i = 0; i < eh->e_phnum; i++)
		if (ph[i].p_type == PT_LOAD && ph[i].p_vaddr + ph[i].p_memsz > hi)
			hi = ph[i].p_vaddr + ph[i].p_memsz;
	L->size = (hi + 0xfff) & ~0xfffu;
	/* Single RWE segment + TEXTREL: map everything RWX. */
	L->base = mmap(0, L->size, PROT_READ | PROT_WRITE | PROT_EXEC,
		       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (L->base == MAP_FAILED) {
		perror("hgl: mmap");
		return -1;
	}
	for (int i = 0; i < eh->e_phnum; i++) {
		if (ph[i].p_type != PT_LOAD)
			continue;
		if (ph[i].p_offset + ph[i].p_filesz > len) {
			fprintf(stderr, "hgl: truncated segment\n");
			return -1;
		}
		memcpy(L->base + ph[i].p_vaddr, img + ph[i].p_offset, ph[i].p_filesz);
	}
	return 0;
}

static void *lookup(struct hgl_lib *L, uint32_t symidx, hgl_resolve_fn resolve,
		    int *missing)
{
	const Elf32_Sym *s = &L->symtab[symidx];
	const char *name = L->strtab + s->st_name;
	/* DT_SYMBOLIC: own definitions win. */
	if (s->st_shndx != SHN_UNDEF)
		return L->base + s->st_value;
	void *p = resolve ? resolve(name) : 0;
	if (!p) {
		if (ELF32_ST_BIND(s->st_info) != STB_WEAK) {
			fprintf(stderr, "hgl: unresolved import: %s\n", name);
			(*missing)++;
		}
	}
	return p;
}

static int relocate(struct hgl_lib *L, const Elf32_Rel *r, size_t sz,
		    hgl_resolve_fn resolve, int *missing)
{
	for (size_t i = 0; i < sz / sizeof *r; i++) {
		uint32_t *where = (uint32_t *)(L->base + r[i].r_offset);
		uint32_t type = ELF32_R_TYPE(r[i].r_info);
		uint32_t sym = ELF32_R_SYM(r[i].r_info);
		switch (type) {
		case R_ARM_NONE:
			break;
		case R_ARM_RELATIVE:
			*where += (uint32_t)L->base;
			break;
		case R_ARM_GLOB_DAT:
		case R_ARM_JUMP_SLOT:
			*where = (uint32_t)lookup(L, sym, resolve, missing);
			break;
		case R_ARM_ABS32:
			*where += (uint32_t)lookup(L, sym, resolve, missing);
			break;
		default:
			fprintf(stderr, "hgl: unsupported reloc type %u at 0x%x\n",
				type, r[i].r_offset);
			return -1;
		}
	}
	return 0;
}

struct hgl_lib *hgl_load(const char *path, hgl_resolve_fn resolve, int allow_missing)
{
	int fd = open(path, O_RDONLY);
	if (fd < 0) {
		perror(path);
		return 0;
	}
	struct stat st;
	fstat(fd, &st);
	uint8_t *img = mmap(0, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
	close(fd);
	if (img == MAP_FAILED) {
		perror("hgl: mmap file");
		return 0;
	}

	struct hgl_lib *L = calloc(1, sizeof *L);
	if (map_segments(L, img, st.st_size))
		goto fail;

	const Elf32_Ehdr *eh = (const void *)img;
	const Elf32_Phdr *ph = (const void *)(img + eh->e_phoff);
	Elf32_Dyn *dyn = 0;
	for (int i = 0; i < eh->e_phnum; i++)
		if (ph[i].p_type == PT_DYNAMIC)
			dyn = (Elf32_Dyn *)(L->base + ph[i].p_vaddr);
	if (!dyn) {
		fprintf(stderr, "hgl: no PT_DYNAMIC\n");
		goto fail;
	}

	Elf32_Rel *rel = 0, *jmprel = 0;
	size_t relsz = 0, pltrelsz = 0, init_arraysz = 0;
	uint32_t *hash = 0, *init_array = 0;
	void (*init)(void) = 0;
	for (Elf32_Dyn *d = dyn; d->d_tag != DT_NULL; d++) {
		uint8_t *p = L->base + d->d_un.d_ptr;
		switch (d->d_tag) {
		case DT_SYMTAB:       L->symtab = (Elf32_Sym *)p; break;
		case DT_STRTAB:       L->strtab = (const char *)p; break;
		case DT_HASH:         hash = (uint32_t *)p; break;
		case DT_REL:          rel = (Elf32_Rel *)p; break;
		case DT_RELSZ:        relsz = d->d_un.d_val; break;
		case DT_JMPREL:       jmprel = (Elf32_Rel *)p; break;
		case DT_PLTRELSZ:     pltrelsz = d->d_un.d_val; break;
		case DT_INIT:         init = (void (*)(void))p; break;
		case DT_INIT_ARRAY:   init_array = (uint32_t *)p; break;
		case DT_INIT_ARRAYSZ: init_arraysz = d->d_un.d_val; break;
		case DT_RELA:
			fprintf(stderr, "hgl: RELA not supported\n");
			goto fail;
		}
	}
	if (!L->symtab || !L->strtab || !hash) {
		fprintf(stderr, "hgl: missing SYMTAB/STRTAB/HASH\n");
		goto fail;
	}
	L->nsyms = hash[1]; /* nchain == number of symbols */

	int missing = 0;
	if (rel && relocate(L, rel, relsz, resolve, &missing))
		goto fail;
	if (jmprel && relocate(L, jmprel, pltrelsz, resolve, &missing))
		goto fail;
	if (missing && !allow_missing) {
		fprintf(stderr, "hgl: %d unresolved imports, refusing to run\n", missing);
		goto fail;
	}
	__builtin___clear_cache((char *)L->base, (char *)L->base + L->size);

	munmap(img, st.st_size);
	hgl_blob_base = (uintptr_t)L->base;

	if (init)
		init();
	/* INIT_ARRAY entries were fixed up by R_ARM_RELATIVE. */
	for (size_t i = 0; i < init_arraysz / 4; i++)
		if (init_array[i] && init_array[i] != 0xffffffffu)
			((void (*)(void))init_array[i])();
	return L;

fail:
	munmap(img, st.st_size);
	if (L->base && L->base != MAP_FAILED)
		munmap(L->base, L->size);
	free(L);
	return 0;
}

void *hgl_sym(struct hgl_lib *L, const char *name)
{
	for (uint32_t i = 1; i < L->nsyms; i++) {
		const Elf32_Sym *s = &L->symtab[i];
		if (s->st_shndx != SHN_UNDEF && !strcmp(L->strtab + s->st_name, name))
			return L->base + s->st_value;
	}
	return 0;
}

void *hgl_base(struct hgl_lib *L)
{
	return L->base;
}
