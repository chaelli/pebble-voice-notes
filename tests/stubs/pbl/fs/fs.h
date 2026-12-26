#pragma once
#include <stddef.h>
#define PBL_FS_O_READ 1
#define PBL_FS_O_WRITE 2
#define PBL_FS_O_RDWR 3
#define PBL_FS_O_CREATE 4
#define PBL_FS_O_REPLACE 8
#define PBL_FS_SEEK_SET 0
struct pbl_fs_file { void *filep; };
int pbl_fs_open(struct pbl_fs_file *file, const char *name, int flags);
int pbl_fs_close(struct pbl_fs_file *file);
int pbl_fs_discard(struct pbl_fs_file *file);
int pbl_fs_unlink(const char *name);
int pbl_fs_truncate(struct pbl_fs_file *file, int size);
int pbl_fs_size(struct pbl_fs_file *file);
int pbl_fs_seek(struct pbl_fs_file *file, int offset, int whence);
int pbl_fs_read(struct pbl_fs_file *file, void *data, int length);
int pbl_fs_write(struct pbl_fs_file *file, const void *data, int length);
