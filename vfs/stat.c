#include <errno.h>

#include "vfs.h"

/*
 * Get file status.
 */
int vfs_stat(struct inode *root, const char *filename, struct stat *statbuf)
{
	struct inode *inode;

	/* get inode */
	inode = vfs_namei(root, NULL, filename, 0);
	if (!inode)
		return -ENOENT;

	/* copy status */
	statbuf->st_ino = inode->i_ino;
	statbuf->st_mode = inode->i_mode;
	statbuf->st_nlink = inode->i_nlinks;
	statbuf->st_uid = inode->i_uid;
	statbuf->st_gid = inode->i_gid;
	statbuf->st_size = inode->i_size;
	statbuf->st_atim = inode->i_atime;
	statbuf->st_mtim = inode->i_mtime;
	statbuf->st_ctim = inode->i_ctime;
	statbuf->st_blksize = inode->i_sb->s_blocksize ? inode->i_sb->s_blocksize : 4096;
	statbuf->st_blocks = inode->i_blocks ? inode->i_blocks : (inode->i_size + 511) / 512;

	/* release inode */
	vfs_iput(inode);

	return 0;
}
