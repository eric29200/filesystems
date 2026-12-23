#include <stdlib.h>
#include <errno.h>

#include "memfs.h"

/*
 * Test file names equality.
 */
static inline int memfs_name_match(const char *name, size_t len, struct memfs_dir_entry *de)
{
	/* check dir entry */
	if (!de || !de->d_inode || len > MEMFS_NAME_LEN)
		return 0;

	return len == de->d_name_len && !memcmp(name, de->d_name, len);
}

/*
 * Find a MemFS entry in a directory.
 */
static int memfs_find_entry(struct inode *dir, const char *name, size_t name_len, struct memfs_dir_entry **res_de)
{
	struct memfs_dir_entry *de;
	uint32_t pos;

	/* read all entries */
	for (pos = 0; pos < dir->i_size;) {
		/* check next entry */
		de = (struct memfs_dir_entry *) (memfs_i(dir)->i_data + pos);
		if (de->d_rec_len <= 0)
			return -ENOENT;

		/* skip null entry */
		if (de->d_inode == 0) {
			pos += de->d_rec_len;
			continue;
		}

		/* check name */
		if (memfs_name_match(name, name_len, de)) {
			*res_de = de;
			return 0;
		}

		/* update position */
		pos += de->d_rec_len;
	}

	return -ENOENT;
}

/*
 * Add an entry in a directory.
 */
int memfs_add_entry(struct inode *dir, const char *name, size_t name_len, ino_t ino)
{
	struct memfs_dir_entry *de;
	uint16_t rec_len;
	uint32_t pos;

	/* check file name */
	if (!name_len)
		return -EINVAL;
	if (name_len > MEMFS_NAME_LEN)
		return -ENAMETOOLONG;

	/* compute record length */
	rec_len = MEMFS_DIR_REC_LEN(name_len);

	/* try to find a free entry */
	for (pos = 0; pos < dir->i_size;) {
		/* check next entry */
		de = (struct memfs_dir_entry *) (memfs_i(dir)->i_data + pos);
		if (de->d_rec_len <= 0)
			return -ENOENT;

		/* free entry with enough space */
		if (de->d_inode == 0 && de->d_rec_len >= rec_len) {
			rec_len = de->d_rec_len;
			goto found_entry;
		}

		/* go to next entry */
		pos += de->d_rec_len;
		de = (struct memfs_dir_entry *) ((char *) de + de->d_rec_len);
	}

	/* grow directory */
	memfs_i(dir)->i_data = (char *) realloc(memfs_i(dir)->i_data, dir->i_size + rec_len);
	if (!memfs_i(dir)->i_data)
		return -ENOMEM;

	/* go to new entry */
	de = (struct memfs_dir_entry *) (memfs_i(dir)->i_data + dir->i_size);
	dir->i_size += rec_len;
	dir->i_dirt = 1;
	goto found_entry;

	return -EINVAL;
found_entry:
	/* set new entry */
	de->d_rec_len = rec_len;
	de->d_inode = ino;
	de->d_name_len = name_len;
	de->d_fileype = 0;
	memcpy(de->d_name, name, name_len);

	/* update parent directory */
	dir->i_mtime = dir->i_ctime = current_time();
	dir->i_dirt = 1;

	return 0;
}

/*
 * Check if a directory is empty.
 */
static int memfs_empty_dir(struct inode *inode)
{
	struct memfs_dir_entry *de, *de1;
	uint32_t offset;

	/* check directory size : must contain '.' and '..' */
	if (inode->i_size < MEMFS_DIR_REC_LEN(1) + MEMFS_DIR_REC_LEN(2)) {
		fprintf(stderr, "MemFS : bad directory size %ld (inode = %ld)\n", inode->i_size, inode->i_ino);
		return 1;
	}

	/* get first 2 entries */
	de = (struct memfs_dir_entry *) memfs_i(inode)->i_data;
	de1 = (struct memfs_dir_entry *) ((char *) de + de->d_rec_len);

	/* first 2 entries must be '.' and '..' */
	if (de->d_inode != inode->i_ino || !de1->d_inode || de->d_name_len != 1
			|| memcmp(".", de->d_name, 1) || de1->d_name_len != 2 || memcmp("..", de1->d_name, 2)) {
		fprintf(stderr, "MemFS : bad directory (inode = %ld) : no '.' or '..'\n", inode->i_ino);
		return 1;
	}

	/* try to find an entry */
	offset = de->d_rec_len + de1->d_rec_len;
	de = (struct memfs_dir_entry *) ((char *) de1 + de1->d_rec_len);
	while (offset < inode->i_size) {
		/* check entry */
		if (de->d_rec_len <= 0)
			return 1;

		/* entry found */
		if (de->d_inode)
			return 0;

		/* go to next entry */
		offset += de->d_rec_len;
		de = (struct memfs_dir_entry *) ((char *) de + de->d_rec_len);
	}

	return 1;
}

/*
 * Check if directory ancestor is an ancestor of dir (or is dir itself).
 */
static int memfs_is_ancestor(struct inode *ancestor, struct inode *dir)
{
	struct memfs_dir_entry *de;
	struct inode *inode, *parent;

	for (inode = dir, inode->i_ref++;;) {
		/* found ancestor */
		if (inode->i_ino == ancestor->i_ino) {
			vfs_iput(inode);
			return 1;
		}

		/* reached root */
		if (inode->i_ino == MEMFS_ROOT_INODE || memfs_find_entry(inode, "..", 2, &de))
			break;

		/* go to parent directory */
		parent = vfs_iget(inode->i_sb, de->d_inode);
		vfs_iput(inode);
		inode = parent;
		if (!inode)
			return 0;
	}

	vfs_iput(inode);
	return 0;
}

/*
 * Lookup for a file in a directory.
 */
int memfs_lookup(struct inode *dir, const char *name, size_t name_len, struct inode **res_inode)
{
	struct memfs_dir_entry *de;
	ino_t ino;
	int err;

	/* check dir */
	if (!dir)
		return -ENOENT;

	/* dir must be a directory */
	if (!S_ISDIR(dir->i_mode)) {
		vfs_iput(dir);
		return -ENOENT;
	}

	/* find entry */
	err = memfs_find_entry(dir, name, name_len, &de);
	if (err) {
		vfs_iput(dir);
		return -ENOENT;
	}

	/* get inode number */
	ino = de->d_inode;

	/* get inode */
	*res_inode = vfs_iget(dir->i_sb, ino);
	if (!*res_inode) {
		vfs_iput(dir);
		return -EACCES;
	}

	vfs_iput(dir);
	return 0;
}

/*
 * Create a file in a directory.
 */
int memfs_create(struct inode *dir, const char *name, size_t name_len, mode_t mode, struct inode **res_inode)
{
	struct inode *inode, *tmp;
	int err;

	/* check directory */
	*res_inode = NULL;
	if (!dir)
		return -ENOENT;

	/* check if file already exists */
	dir->i_ref++;
	if (memfs_lookup(dir, name, name_len, &tmp) == 0) {
		vfs_iput(tmp);
		vfs_iput(dir);
		return -EEXIST;
	}

	/* create a new inode */
	inode = memfs_new_inode(dir->i_sb, S_IFREG | mode);
	if (!inode) {
		vfs_iput(dir);
		return -ENOSPC;
	}

	/* mark inode dirty */
	inode->i_dirt = 1;

	/* add new entry to dir */
	err = memfs_add_entry(dir, name, name_len, inode->i_ino);
	if (err) {
		inode->i_nlinks--;
		vfs_iput(inode);
		vfs_iput(dir);
		return err;
	}

	/* set result inode */
	*res_inode = inode;

	/* release directory */
	vfs_iput(dir);

	return 0;
}

/*
 * Make a directory.
 */
int memfs_mkdir(struct inode *dir, const char *name, size_t name_len, mode_t mode)
{
	struct memfs_dir_entry *de;
	struct inode *inode;
	int err;

	/* check if file exists */
	err = memfs_find_entry(dir, name, name_len, &de);
	if (!err) {
		vfs_iput(dir);
		return -EEXIST;
	}

	/* allocate a new inode */
	inode = memfs_new_inode(dir->i_sb, S_IFDIR | mode);
	if (!inode) {
		vfs_iput(dir);
		return -ENOMEM;
	}

	/* mark inode dirty */
	inode->i_dirt = 1;

	/* add '.' entry */
	err = memfs_add_entry(inode, ".", 1, inode->i_ino);
	if (err) {
		inode->i_nlinks = 0;
		vfs_iput(inode);
		vfs_iput(dir);
		return err;
	}

	/* add '..' entry */
	err = memfs_add_entry(inode, "..", 2, dir->i_ino);
	if (err) {
		inode->i_nlinks = 0;
		vfs_iput(inode);
		vfs_iput(dir);
		return err;
	}

	/* add entry to parent dir */
	err = memfs_add_entry(dir, name, name_len, inode->i_ino);
	if (err) {
		inode->i_nlinks = 0;
		vfs_iput(inode);
		vfs_iput(dir);
		return err;
	}

	/* update directory links and mark it dirty */
	dir->i_nlinks++;
	dir->i_dirt = 1;

	/* release inode */
	vfs_iput(dir);
	vfs_iput(inode);

	return 0;
}

/*
 * Remove a directory.
 */
int memfs_rmdir(struct inode *dir, const char *name, size_t name_len)
{
	struct memfs_dir_entry *de;
	struct inode *inode;
	int err;

	/* check if file exists */
	err = memfs_find_entry(dir, name, name_len, &de);
	if (err) {
		vfs_iput(dir);
		return err;
	}

	/* get inode */
	inode = vfs_iget(dir->i_sb, de->d_inode);
	if (!inode) {
		vfs_iput(dir);
		return -ENOENT;
	}

	/* remove directories only */
	if (!S_ISDIR(inode->i_mode)) {
		vfs_iput(inode);
		vfs_iput(dir);
		return -ENOTDIR;
	}

	/* do not allow to remove '.' */
	if (inode->i_ino == dir->i_ino) {
		vfs_iput(inode);
		vfs_iput(dir);
		return -EINVAL;
 	}

	/* directory must be empty */
	if (!memfs_empty_dir(inode)) {
		vfs_iput(inode);
		vfs_iput(dir);
		return -ENOTEMPTY;
	}

	/* remove entry */
	de->d_inode = 0;

	/* update dir */
	dir->i_ctime = dir->i_mtime = current_time();
	dir->i_nlinks--;
	dir->i_dirt = 1;

	/* update inode */
	inode->i_ctime = dir->i_ctime;
	inode->i_nlinks = 0;
	inode->i_dirt = 1;

	/* release inode and directory */
	vfs_iput(inode);
	vfs_iput(dir);

	return 0;
}

/*
 * Make a new name for a file (= hard link).
 */
int memfs_link(struct inode *old_inode, struct inode *dir, const char *name, size_t name_len)
{
	struct memfs_dir_entry *de;
	int err;

	/* check if new file exists */
	err = memfs_find_entry(dir, name, name_len, &de);
	if (!err) {
		vfs_iput(old_inode);
		vfs_iput(dir);
		return -EEXIST;
	}

	/* add entry */
	err = memfs_add_entry(dir, name, name_len, old_inode->i_ino);
	if (err) {
		vfs_iput(old_inode);
		vfs_iput(dir);
		return err;
	}

	/* update old inode */
	old_inode->i_ctime = current_time();
	old_inode->i_nlinks++;
	old_inode->i_dirt = 1;

	/* release inodes */
	vfs_iput(old_inode);
	vfs_iput(dir);

	return 0;
}

/*
 * Unlink (remove) a file.
 */
int memfs_unlink(struct inode *dir, const char *name, size_t name_len)
{
	struct memfs_dir_entry *de;
	struct inode *inode;
	int err;

	/* get directory entry */
	err = memfs_find_entry(dir, name, name_len, &de);
	if (err) {
		vfs_iput(dir);
		return -ENOENT;
	}

	/* get inode */
	inode = vfs_iget(dir->i_sb, de->d_inode);
	if (!inode) {
		vfs_iput(dir);
		return -ENOENT;
	}

	/* remove regular files only */
	if (S_ISDIR(inode->i_mode)) {
		err = -EISDIR;
		goto out;
	}

	/* delete entry */
	de->d_inode = 0;

	/* update directory */
	dir->i_ctime = dir->i_mtime = current_time();
	dir->i_dirt = 1;

	/* update inode */
	inode->i_ctime = dir->i_ctime;
	inode->i_nlinks--;
	inode->i_dirt = 1;

out:
	vfs_iput(inode);
	vfs_iput(dir);
	return err;
}

/*
 * Create a symbolic link.
 */
int memfs_symlink(struct inode *dir, const char *name, size_t name_len, const char *target)
{
	struct memfs_dir_entry *de;
	struct inode *inode;
	int err;

	/* create a new inode */
	inode = memfs_new_inode(dir->i_sb, S_IFLNK | 0777);
	if (!inode) {
		vfs_iput(dir);
		return -ENOSPC;
	}

	/* copy file name to file's data */
	memfs_i(inode)->i_data = strdup(target);
	if (!memfs_i(inode)->i_data) {
		inode->i_nlinks = 0;
		vfs_iput(inode);
		vfs_iput(dir);
		return -ENOSPC;
	}

	/* update inode size */
	inode->i_size = strlen(target);
	inode->i_dirt = 1;

	/* check if file exists */
	err = memfs_find_entry(dir, name, name_len, &de);
	if (!err) {
		inode->i_nlinks = 0;
		vfs_iput(inode);
		vfs_iput(dir);
		return -EEXIST;
	}

	/* add entry */
	err = memfs_add_entry(dir, name, name_len, inode->i_ino);
	if (err) {
		inode->i_nlinks = 0;
		vfs_iput(inode);
		vfs_iput(dir);
		return err;
	}

	/* release inode */
	vfs_iput(inode);
	vfs_iput(dir);

	return 0;
}

/*
 * Rename a file.
 */
int memfs_rename(struct inode *old_dir, const char *old_name, size_t old_name_len, struct inode *new_dir, const char *new_name, size_t new_name_len)
{
	struct inode *old_inode = NULL, *new_inode = NULL;
	struct memfs_dir_entry *old_de, *new_de, *de;
	size_t old_de_off;
	int err;

	/* find old entry */
	err = memfs_find_entry(old_dir, old_name, old_name_len, &old_de);
	if (err)
		goto out;

	/* remember entry offset : memfs_add_entry() may reallocate directory data */
	old_de_off = (char *) old_de - memfs_i(old_dir)->i_data;

	/* get old inode */
	old_inode = vfs_iget(old_dir->i_sb, old_de->d_inode);
	if (!old_inode) {
		err = -ENOSPC;
		goto out;
	}

	/* do not allow to move a directory inside itself */
	if (S_ISDIR(old_inode->i_mode) && old_dir->i_ino != new_dir->i_ino && memfs_is_ancestor(old_inode, new_dir)) {
		err = -EINVAL;
		goto out;
	}

	/* find new entry (if exists) or add new one */
	err = memfs_find_entry(new_dir, new_name, new_name_len, &new_de);
	if (!err) {
		/* get new inode */
		new_inode = vfs_iget(new_dir->i_sb, new_de->d_inode);
		if (!new_inode) {
			err = -ENOSPC;
			goto out;
		}

		/* same inode : exit */
		if (old_inode->i_ino == new_inode->i_ino) {
			err = 0;
			goto out;
		}

		/* a directory can only replace an empty directory, a file can only replace a file */
		if (S_ISDIR(old_inode->i_mode) && !S_ISDIR(new_inode->i_mode)) {
			err = -ENOTDIR;
			goto out;
		}
		if (!S_ISDIR(old_inode->i_mode) && S_ISDIR(new_inode->i_mode)) {
			err = -EISDIR;
			goto out;
		}
		if (S_ISDIR(new_inode->i_mode) && !memfs_empty_dir(new_inode)) {
			err = -ENOTEMPTY;
			goto out;
		}

		/* modify new directory entry inode */
		new_de->d_inode = old_inode->i_ino;

		/* update new inode */
		/* update new inode (a replaced directory loses its '.' link and its parent's '..' link) */
		if (S_ISDIR(new_inode->i_mode)) {
			new_inode->i_nlinks = 0;
			new_dir->i_nlinks--;
		} else {
			new_inode->i_nlinks--;
		}
		new_inode->i_ctime = current_time();
		new_inode->i_dirt = 1;
	} else {
		/* add new entry */
		err = memfs_add_entry(new_dir, new_name, new_name_len, old_inode->i_ino);
		if (err)
			goto out;
	}

	/* remove old directory entry */
	old_de = (struct memfs_dir_entry *) (memfs_i(old_dir)->i_data + old_de_off);
	old_de->d_inode = 0;

	/* directory moved to another directory : update '..' entry (second entry) and links */
	if (S_ISDIR(old_inode->i_mode) && old_dir->i_ino != new_dir->i_ino) {
		de = (struct memfs_dir_entry *) memfs_i(old_inode)->i_data;
		de = (struct memfs_dir_entry *) ((char *) de + de->d_rec_len);
		de->d_inode = new_dir->i_ino;

		old_dir->i_nlinks--;
		new_dir->i_nlinks++;
	}

	/* update old and new directories */
	old_dir->i_atime = old_dir->i_mtime = current_time();
	old_dir->i_dirt = 1;
	new_dir->i_atime = new_dir->i_mtime = current_time();
	new_dir->i_dirt = 1;

	err = 0;
out:
	/* release inodes */
	vfs_iput(old_inode);
	vfs_iput(new_inode);
	vfs_iput(old_dir);
	vfs_iput(new_dir);
	return err;
}
