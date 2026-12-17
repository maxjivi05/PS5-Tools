#ifndef PS5T_PLDMGR_H
#define PS5T_PLDMGR_H

#include <stddef.h>

#define PLDMGR_ELF "pldmgr.elf"

int pldmgr_present(char *version, size_t cap);
int pldmgr_install(const char *src, const char *filename, char *slot, size_t cap, char *err, size_t ecap);
int pldmgr_launch(const char *slot);
int pldmgr_autoload_add(const char *slot, int *added, char *err, size_t ecap);
int pldmgr_autoload_put(const char *slot, int front, int *added, char *err, size_t ecap);
int pldmgr_autoload_drop(const char *filename, int *removed, char *err, size_t ecap);
int pldmgr_refresh(const char *src, const char *filename);

#endif
