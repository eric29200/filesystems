#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>

#include "vfs.h"

/*
 * Get an empty file.
 */
static struct file *vfs_get_empty_file()
{
	struct file *filp;

	/* allocate new file */
	filp = (struct file *) malloc(sizeof(struct file));
	if (!filp)
		return NULL;

	/* memzero file */
	memset(filp, 0, sizeof(struct file));

	/* set reference */
	filp->f_ref = 1;

	return filp;
}

/*
 * Open a file.
 */
int vfs_open(struct inode *root, const char *pathname, int flags, mode_t mode, struct file **res_filp)
{
	struct inode *inode;
	struct file *filp;
	int err;

	/* reset result */
	*res_filp = NULL;

	/* get an empty file */
	filp = vfs_get_empty_file();
	if (!filp)
		return -ENOMEM;

	/* open file */
	err = vfs_open_namei(root, pathname, flags, mode, &inode);
	if (err) {
		free(filp);
		return err;
	}

	/* set file */
	filp->f_mode = inode->i_mode;
	filp->f_inode = inode;
	filp->f_flags = flags;
	filp->f_pos = 0;
	filp->f_op = inode->i_op ? inode->i_op->fops : NULL;

	/* specific open function */
	if (filp->f_op && filp->f_op->open) {
		err = filp->f_op->open(filp);
		if (err) {
			vfs_iput(inode);
			free(filp);
			return err;
		}
	}

	*res_filp = filp;
	return 0;
}

/*
 * Close a file.
 */
int vfs_close(struct file *filp)
{
	/* check file */
	if (!filp)
		return -EINVAL;

	/* release file if not used anymore */
	filp->f_ref--;
	if (filp->f_ref <= 0) {
		/* specific close operation */
		if (filp->f_op && filp->f_op->close)
			filp->f_op->close(filp);

		/* release inode */
		vfs_iput(filp->f_inode);

		/* free file */
		free(filp);
	}

	return 0;
}

/*
 * Change mode of a file.
 */
int vfs_chmod(struct inode *root, const char *pathname, mode_t mode)
{
	struct inode *inode;

	/* get inode */
	inode = vfs_namei(root, NULL, pathname, 1);
	if (!inode)
		return -ENOENT;

	/* adjust mode */
	if (mode == (mode_t) -1)
		mode = inode->i_mode;

	/* change mode */
	inode->i_mode = (inode->i_mode & S_IFMT) | (mode & ~S_IFMT);
	inode->i_ctime = current_time();

	/* release inode */
	inode->i_dirt = 1;
	vfs_iput(inode);

	return 0;
}

/*
 * Change file's owner.
 */
int vfs_chown(struct inode *root, const char *pathname, uid_t uid, gid_t gid, int flags)
{
	struct inode *inode;

	/* get inode */
	inode = vfs_namei(root, NULL, pathname, flags & AT_SYMLINK_NOFOLLOW ? 0 : 1);
	if (!inode)
		return -ENOENT;

	/* change uid and gid */
	if (uid != (uid_t) -1)
		inode->i_uid = uid;
	if (gid != (gid_t) -1)
		inode->i_gid = gid;
	inode->i_ctime = current_time();

	/* release inode */
	inode->i_dirt = 1;
	vfs_iput(inode);

	return 0;
}

/*
 * Set file's timestamps.
 */
int vfs_utimens(struct inode *root, const char *pathname, const struct timespec times[2], int flags)
{
	struct inode *inode;

	/* get inode */
	inode = vfs_namei(root, NULL, pathname, flags & AT_SYMLINK_NOFOLLOW ? 0 : 1);
	if (!inode)
		return -ENOENT;

	/* set last access time */
	if (times[0].tv_nsec == UTIME_NOW)
		inode->i_atime = current_time();
	else if (times[0].tv_nsec != UTIME_OMIT)
		inode->i_atime = times[0];

	/* set last modification time */
	if (times[1].tv_nsec == UTIME_NOW)
		inode->i_mtime = current_time();
	else if (times[1].tv_nsec != UTIME_OMIT)
		inode->i_mtime = times[1];

	/* release inode */
	inode->i_dirt = 1;
	vfs_iput(inode);

	return 0;
}
