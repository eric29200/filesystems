#include <stdio.h>
#include <errno.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>

#include "minix.h"

/*
 * Test file names equality.
 */
static inline int minix_name_match(const char *name1, size_t len1, const char *name2, size_t max_len)
{
	/* check overflow */
	if (len1 > max_len)
		return 0;

	return strncmp(name1, name2, len1) == 0 && (len1 == max_len || name2[len1] == 0);
}

/*
 * Find a Minix entry in a directory.
 */
static struct buffer_head *minix_find_entry(struct inode *dir, const char *name, size_t name_len, void **res_de)
{
	struct minix_sb_info *sbi = minix_sb(dir->i_sb);
	int nb_entries, nb_entries_per_block, i;
	struct buffer_head *bh = NULL;
	struct minix1_dir_entry *de1;
	struct minix3_dir_entry *de3;
	char *de, *de_name;

	/* check file name length */
	if (!name_len || name_len > sbi->s_name_len)
		return NULL;

	/* compute number of entries in directory */
	nb_entries = dir->i_size / sbi->s_dirsize;
	nb_entries_per_block = dir->i_sb->s_blocksize / sbi->s_dirsize;

	/* walk through all entries */
	for (i = 0; i < nb_entries; i++) {
		/* read next block if needed */
		if (i % nb_entries_per_block == 0) {
			/* release previous block */
			brelse(bh);

			/* read next block */
			bh = minix_bread(dir, i / nb_entries_per_block, 0);
			if (!bh)
				return NULL;
		}
																		 
		/* get directory entry */
		de = bh->b_data + (i % nb_entries_per_block) * sbi->s_dirsize;
		if (sbi->s_version == MINIX_V3) {
			de3 = (struct minix3_dir_entry *) de;
			de_name = de3->d_name;
		} else {
			de1 = (struct minix1_dir_entry *) de;
			de_name = de1->d_name;
		}

		/* name match */
		if (minix_name_match(name, name_len, de_name, sbi->s_name_len)) {
			*res_de = de;
			return bh;
		}
	}

	/* free block buffer */
	brelse(bh);
	return NULL;
}

/*
 * Add a Minix entry in a directory.
 */
static int minix_add_entry(struct inode *dir, const char *name, size_t name_len, struct inode *inode)
{
	struct minix_sb_info *sbi = minix_sb(dir->i_sb);
	int nb_entries, nb_entries_per_block, i;
	struct minix1_dir_entry *de1 = NULL;
	struct minix3_dir_entry *de3 = NULL;
	struct buffer_head *bh = NULL;
	char *de, *de_name;
	ino_t de_ino;

	/* check file name */
	if (!name_len)
		return -EINVAL;
	if (name_len > sbi->s_name_len)
		return -ENAMETOOLONG;

	/* compute number of entries in directory */
	nb_entries = dir->i_size / sbi->s_dirsize;
	nb_entries_per_block = dir->i_sb->s_blocksize / sbi->s_dirsize;

	/* walk through all entries */
	for (i = 0; i <= nb_entries; i++) {
		/* read next block if needed */
		if (i % nb_entries_per_block == 0) {
			/* release previous block */
			brelse(bh);

			/* read next block */
			bh = minix_bread(dir, i / nb_entries_per_block, 1);
			if (!bh)
				return -EIO;
		}

		/* last entry : update directory size */
		if (i == nb_entries) {
			dir->i_size = (i + 1) * sbi->s_dirsize;
			dir->i_dirt = 1;
		}
																		 
		/* get directory entry */
		de = bh->b_data + (i % nb_entries_per_block) * sbi->s_dirsize;
		if (sbi->s_version == MINIX_V3) {
			de3 = (struct minix3_dir_entry *) de;
			de_ino = de3->d_inode;
			de_name = de3->d_name;
		} else {
			de1 = (struct minix1_dir_entry *) de;
			de_ino = de1->d_inode;
			de_name = de1->d_name;
		}

		/* found a free entry */
		if (!de_ino)
			goto found_free_entry;
	}

	/* free block buffer */
	brelse(bh);
	return -EINVAL;
found_free_entry:
	/* set new entry */
	memset(de_name, 0, sbi->s_name_len);
	memcpy(de_name, name, name_len);

	/* set new entry inode */
	if (sbi->s_version == MINIX_V3)
		de3->d_inode = inode->i_ino;
	else
		de1->d_inode = inode->i_ino;

	/* mark buffer dirty and release it */
	bh->b_dirt = 1;
	brelse(bh);

	/* update parent directory */
	dir->i_mtime = dir->i_ctime = current_time();
	dir->i_dirt = 1;

	return 0;
}

/*
 * Check if a Minix directory is empty (returns 1 if directory is empty).
 */
static int minix_empty_dir(struct inode *dir)
{
	struct minix_sb_info *sbi = minix_sb(dir->i_sb);
	int nb_entries, nb_entries_per_block, i;
	struct buffer_head *bh = NULL;
	ino_t ino;
	char *de;

	/* check if dir is a directory */
	if (S_ISREG(dir->i_mode))
		return 0;

	/* compute number of entries in directory */
	nb_entries = dir->i_size / sbi->s_dirsize;
	nb_entries_per_block = dir->i_sb->s_blocksize / sbi->s_dirsize;

	/* walk through all entries */
	for (i = 0; i < nb_entries; i++) {
		/* read next block if needed */
		if (i % nb_entries_per_block == 0) {
			/* release previous block */
			brelse(bh);

			/* read next block */
			bh = minix_bread(dir, i / nb_entries_per_block, 0);
			if (!bh)
				return 0;
		}
																		 
		/* skip first 2 entries "." and ".." */
		if (i < 2)
			continue;
																		 
		/* get inode number */
		de = bh->b_data + (i % nb_entries_per_block) * sbi->s_dirsize;
		if (sbi->s_version == MINIX_V3)
			ino = ((struct minix3_dir_entry *) de)->d_inode;
		else
			ino = ((struct minix1_dir_entry *) de)->d_inode;

		/* found an entry : directory is not empty */
		if (ino) {
			brelse(bh);
			return 0;
		}
	}

	/* free block buffer */
	brelse(bh);
	return 1;
}

/*
 * Lookup for a file in a directory.
 */
int minix_lookup(struct inode *dir, const char *name, size_t name_len, struct inode **res_inode)
{
	struct minix_sb_info *sbi;
	struct buffer_head *bh;
	ino_t ino;
	void *de;

	/* check dir */
	if (!dir)
		return -ENOENT;

	/* dir must be a directory */
	if (!S_ISDIR(dir->i_mode)) {
		vfs_iput(dir);
		return -ENOENT;
	}

	/* find entry */
	bh = minix_find_entry(dir, name, name_len, &de);
	if (!bh) {
		vfs_iput(dir);
		return -ENOENT;
	}

	/* get inode number */
	sbi = minix_sb(dir->i_sb);
	if (sbi->s_version == MINIX_V3)
		ino = ((struct minix3_dir_entry *) de)->d_inode;
	else
		ino = ((struct minix1_dir_entry *) de)->d_inode;

	/* release block buffer */
	brelse(bh);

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
int minix_create(struct inode *dir, const char *name, size_t name_len, mode_t mode, struct inode **res_inode)
{
	struct inode *inode, *tmp;
	ino_t ino;
	int err;

	/* check directory */
	*res_inode = NULL;
	if (!dir)
		return -ENOENT;

	/* check if file already exists */
	dir->i_ref++;
	if (minix_lookup(dir, name, name_len, &tmp) == 0) {
		vfs_iput(tmp);
		vfs_iput(dir);
		return -EEXIST;
	}

	/* create a new inode */
	inode = minix_new_inode(dir->i_sb);
	if (!inode) {
		vfs_iput(dir);
		return -ENOSPC;
	}

	/* set inode */
	inode->i_op = &minix_file_iops;
	inode->i_mode = S_IFREG | mode;
	inode->i_dirt = 1;

	/* add new entry to dir */
	err = minix_add_entry(dir, name, name_len, inode);
	if (err) {
		inode->i_nlinks--;
		vfs_iput(inode);
		vfs_iput(dir);
		return err;
	}

	/* release inode (to write it on disk) */
	ino = inode->i_ino;
	vfs_iput(inode);

	/* read inode from disk */
	*res_inode = vfs_iget(dir->i_sb, ino);
	if (!*res_inode) {
		vfs_iput(dir);
		return -EACCES;
	}

	/* release directory */
	vfs_iput(dir);

	return 0;
}

/*
 * Unlink (remove) a Minix file.
 */
int minix_unlink(struct inode *dir, const char *name, size_t name_len)
{
	struct minix_sb_info *sbi;
	struct buffer_head *bh;
	struct inode *inode;
	ino_t ino;
	void *de;

	/* get directory entry */
	bh = minix_find_entry(dir, name, name_len, &de);
	if (!bh) {
		vfs_iput(dir);
		return -ENOENT;
	}

	/* get inode number */
	sbi = minix_sb(dir->i_sb);
	if (sbi->s_version == MINIX_V3)
		ino = ((struct minix3_dir_entry *) de)->d_inode;
	else
		ino = ((struct minix1_dir_entry *) de)->d_inode;

	/* get inode */
	inode = vfs_iget(dir->i_sb, ino);
	if (!inode) {
		vfs_iput(dir);
		brelse(bh);
		return -ENOENT;
	}

	/* remove regular files only */
	if (S_ISDIR(inode->i_mode)) {
		vfs_iput(inode);
		vfs_iput(dir);
		brelse(bh);
		return -EISDIR;
	}

	/* reset directory entry */
	memset(de, 0, sbi->s_dirsize);
	bh->b_dirt = 1;
	brelse(bh);

	/* update directory */
	dir->i_ctime = dir->i_mtime = current_time();
	dir->i_dirt = 1;

	/* update inode */
	inode->i_ctime = dir->i_ctime;
	inode->i_nlinks--;
	inode->i_dirt = 1;

	/* release inode */
	vfs_iput(inode);
	vfs_iput(dir);

	return 0;
}

/*
 * Make a Minix directory.
 */
int minix_mkdir(struct inode *dir, const char *name, size_t name_len, mode_t mode)
{
	struct minix1_dir_entry *de1;
	struct minix3_dir_entry *de3;
	struct minix_sb_info *sbi;
	struct buffer_head *bh;
	struct inode *inode;
	void *de;
	int err;

	/* check if file exists */
	bh = minix_find_entry(dir, name, name_len, &de);
	if (bh) {
		brelse(bh);
		vfs_iput(dir);
		return -EEXIST;
	}

	/* allocate a new inode */
	inode = minix_new_inode(dir->i_sb);
	if (!inode) {
		vfs_iput(dir);
		return -ENOMEM;
	}

	/* set inode */
	sbi = minix_sb(dir->i_sb);
	inode->i_op = &minix_dir_iops;
	inode->i_mode = S_IFDIR | mode;
	inode->i_nlinks = 2;
	inode->i_size = sbi->s_dirsize * 2;
	inode->i_dirt = 1;

	/* read first block */
	bh = minix_bread(inode, 0, 1);
	if (!bh) {
		inode->i_nlinks = 0;
		vfs_iput(inode);
		vfs_iput(dir);
		return -ENOSPC;
	}

	/* add '.' and '..' entries */
	if (sbi->s_version == MINIX_V3) {
		/* add '.' entry */
		de3 = (struct minix3_dir_entry *) bh->b_data;
		de3->d_inode = inode->i_ino;
		strcpy(de3->d_name, ".");

		/* add '..' entry */
		de3 = (struct minix3_dir_entry *) (bh->b_data + sbi->s_dirsize);
		de3->d_inode = dir->i_ino;
		strcpy(de3->d_name, "..");
	} else {
		/* add '.' entry */
		de1 = (struct minix1_dir_entry *) bh->b_data;
		de1->d_inode = inode->i_ino;
		strcpy(de1->d_name, ".");

		/* add '..' entry */
		de1 = (struct minix1_dir_entry *) (bh->b_data + sbi->s_dirsize);
		de1->d_inode = dir->i_ino;
		strcpy(de1->d_name, "..");
	}

	/* release first block */
	bh->b_dirt = 1;
	brelse(bh);

	/* add entry to parent dir */
	err = minix_add_entry(dir, name, name_len, inode);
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
 * Remove a Minix directory.
 */
int minix_rmdir(struct inode *dir, const char *name, size_t name_len)
{
	struct minix_sb_info *sbi;
	struct buffer_head *bh;
	struct inode *inode;
	ino_t ino;
	void *de;

	/* check if file exists */
	bh = minix_find_entry(dir, name, name_len, &de);
	if (!bh) {
		vfs_iput(dir);
		return -ENOENT;
	}

	/* get inode number */
	sbi = minix_sb(dir->i_sb);
	if (sbi->s_version == MINIX_V3)
		ino = ((struct minix3_dir_entry *) de)->d_inode;
	else
		ino = ((struct minix1_dir_entry *) de)->d_inode;

	/* get inode */
	inode = vfs_iget(dir->i_sb, ino);
	if (!inode) {
		brelse(bh);
		vfs_iput(dir);
		return -ENOENT;
	}

	/* remove directories */
	if (!S_ISDIR(inode->i_mode)) {
		brelse(bh);
		vfs_iput(inode);
		vfs_iput(dir);
		return -ENOTDIR;
	}

	/* do not allow to remove '.' */
	if (inode->i_ino == dir->i_ino) {
		brelse(bh);
		vfs_iput(inode);
		vfs_iput(dir);
		return -EINVAL;
 	}

	/* directory must be empty */
	if (!minix_empty_dir(inode)) {
		brelse(bh);
		vfs_iput(inode);
		vfs_iput(dir);
		return -ENOTEMPTY;
	}

	/* reset entry */
	memset(de, 0, sbi->s_dirsize);
	bh->b_dirt = 1;
	brelse(bh);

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
 * Make a new name for a Minix file (= hard link).
 */
int minix_link(struct inode *old_inode, struct inode *dir, const char *name, size_t name_len)
{
	struct buffer_head *bh;
	void *de;
	int err;

	/* check if new file exists */
	bh = minix_find_entry(dir, name, name_len, &de);
	if (bh) {
		brelse(bh);
		vfs_iput(old_inode);
		vfs_iput(dir);
		return -EEXIST;
	}

	/* add entry */
	err = minix_add_entry(dir, name, name_len, old_inode);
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
 * Create a Minix symbolic link.
 */
int minix_symlink(struct inode *dir, const char *name, size_t name_len, const char *target)
{
	struct buffer_head *bh;
	struct inode *inode;
	int err, i;
	void *de;

	/* create a new inode */
	inode = minix_new_inode(dir->i_sb);
	if (!inode) {
		vfs_iput(dir);
		return -ENOSPC;
	}

	/* set new inode */
	inode->i_op = &minix_file_iops;
	inode->i_mode = S_IFLNK | 0777;
	inode->i_dirt = 1;

	/* read/create first block */
	bh = minix_bread(inode, 0, 1);
	if(!bh) {
		inode->i_nlinks = 0;
		vfs_iput(inode);
		vfs_iput(dir);
		return -ENOSPC;
	}

	/* write file name on first block */
	for (i = 0; target[i] && i < inode->i_sb->s_blocksize - 1; i++)
		bh->b_data[i] = target[i];
	bh->b_data[i] = 0;
	bh->b_dirt = 1;
	brelse(bh);

	/* update inode size */
	inode->i_size = i;
	inode->i_dirt = 1;

	/* check if file exists */
	bh = minix_find_entry(dir, name, name_len, &de);
	if (bh) {
		brelse(bh);
		inode->i_nlinks = 0;
		vfs_iput(inode);
		vfs_iput(dir);
		return -EEXIST;
	}

	/* add entry */
	err = minix_add_entry(dir, name, name_len, inode);
	if (err) {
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
 * Get inode number of a Minix directory entry.
 */
static inline ino_t minix_de_ino(struct minix_sb_info *sbi, void *de)
{
	if (sbi->s_version == MINIX_V3)
		return ((struct minix3_dir_entry *) de)->d_inode;

	return ((struct minix1_dir_entry *) de)->d_inode;
}

/*
 * Check if dir is ancestor (or the same directory).
 */
static int minix_is_ancestor(struct inode *ancestor, struct inode *dir)
{
	struct minix_sb_info *sbi = minix_sb(dir->i_sb);
	struct inode *inode, *parent;
	struct buffer_head *bh;
	ino_t ino;
	void *de;

	dir->i_ref++;
	for (inode = dir;;) {
		/* found ancestor */
		if (inode->i_ino == ancestor->i_ino) {
			vfs_iput(inode);
			return 1;
		}

		/* reached root */
		if (inode->i_ino == MINIX_ROOT_INODE)
			break;

		/* get parent directory */
		bh = minix_find_entry(inode, "..", 2, &de);
		if (!bh)
			break;
		ino = minix_de_ino(sbi, de);
		brelse(bh);

		/* go to parent directory */
		parent = vfs_iget(inode->i_sb, ino);
		vfs_iput(inode);
		inode = parent;
		if (!inode)
			return 0;
	}

	vfs_iput(inode);
	return 0;
}

/*
 * Rename a Minix file.
 */
int minix_rename(struct inode *old_dir, const char *old_name, size_t old_name_len, struct inode *new_dir, const char *new_name, size_t new_name_len)
{
	struct buffer_head *old_bh = NULL, *new_bh = NULL, *bh;
	struct inode *old_inode = NULL, *new_inode = NULL;
	struct minix_sb_info *sbi;
	ino_t old_ino, new_ino;
	void *old_de, *new_de;
	int err;

	/* find old entry */
	old_bh = minix_find_entry(old_dir, old_name, old_name_len, &old_de);
	if (!old_bh) {
		err = -ENOENT;
		goto out;
	}

	/* get old inode number */
	sbi = minix_sb(old_dir->i_sb);
	if (sbi->s_version == MINIX_V3)
		old_ino = ((struct minix3_dir_entry *) old_de)->d_inode;
	else
		old_ino = ((struct minix1_dir_entry *) old_de)->d_inode;

	/* get old inode */
	old_inode = vfs_iget(old_dir->i_sb, old_ino);
	if (!old_inode) {
		err = -ENOSPC;
		goto out;
	}

	/* don't allow to move a directory inside itself */
	if (S_ISDIR(old_inode->i_mode) && old_dir->i_ino != new_dir->i_ino && minix_is_ancestor(old_inode, new_dir)) {
		err = -EINVAL;
		goto out;
	}

	/* find new entry (if exists) or add new one */
	new_bh = minix_find_entry(new_dir, new_name, new_name_len, &new_de);
	if (new_bh) {
		/* get new inode number */
		sbi = minix_sb(new_dir->i_sb);
		if (sbi->s_version == MINIX_V3)
			new_ino = ((struct minix3_dir_entry *) new_de)->d_inode;
		else
			new_ino = ((struct minix1_dir_entry *) new_de)->d_inode;

		/* get new inode */
		new_inode = vfs_iget(new_dir->i_sb, new_ino);
		if (!new_inode) {
			err = -ENOSPC;
			goto out;
		}

		/* same inode : exit */
		if (old_inode->i_ino == new_inode->i_ino) {
			err = 0;
			goto out;
		}

		/* a directory can only replace an empty directory */
		if (S_ISDIR(old_inode->i_mode) && !S_ISDIR(new_inode->i_mode)) {
			err = -ENOTDIR;
			goto out;
		}
		if (!S_ISDIR(old_inode->i_mode) && S_ISDIR(new_inode->i_mode)) {
			err = -EISDIR;
			goto out;
		}
		if (S_ISDIR(new_inode->i_mode) && !minix_empty_dir(new_inode)) {
			err = -ENOTEMPTY;
			goto out;
		}

		/* modify new directory entry inode */
		sbi = minix_sb(old_dir->i_sb);
		if (sbi->s_version == MINIX_V3)
			((struct minix3_dir_entry *) new_de)->d_inode = old_inode->i_ino;
		else
			((struct minix1_dir_entry *) new_de)->d_inode = old_inode->i_ino;

		/* update new inode */
		if (S_ISDIR(new_inode->i_mode)) {
			new_inode->i_nlinks = 0;
			new_dir->i_nlinks--;
		} else {
			new_inode->i_nlinks--;
		}
		new_inode->i_ctime = current_time();
		new_inode->i_dirt = 1;
		new_bh->b_dirt = 1;
	} else {
		/* add new entry */
		err = minix_add_entry(new_dir, new_name, new_name_len, old_inode);
		if (err)
			goto out;
	}

	/* cancel old directory entry */
	sbi = minix_sb(old_dir->i_sb);
	if (sbi->s_version == MINIX_V3) {
		((struct minix3_dir_entry *) old_de)->d_inode = 0;
		memset(((struct minix3_dir_entry *) old_de)->d_name, 0, sbi->s_name_len);
	} else {
		((struct minix1_dir_entry *) old_de)->d_inode = 0;
		memset(((struct minix1_dir_entry *) old_de)->d_name, 0, sbi->s_name_len);
	}
	old_bh->b_dirt = 1;

	/* directory moved to another directory : update '..' entry and links */
	if (S_ISDIR(old_inode->i_mode) && old_dir->i_ino != new_dir->i_ino) {
		bh = minix_bread(old_inode, 0, 0);
		if (bh) {
			if (sbi->s_version == MINIX_V3)
				((struct minix3_dir_entry *) (bh->b_data + sbi->s_dirsize))->d_inode = new_dir->i_ino;
			else
				((struct minix1_dir_entry *) (bh->b_data + sbi->s_dirsize))->d_inode = new_dir->i_ino;
			bh->b_dirt = 1;
			brelse(bh);
		}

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
	/* release buffers and inodes */
	brelse(old_bh);
	brelse(new_bh);
	vfs_iput(old_inode);
	vfs_iput(new_inode);
	vfs_iput(old_dir);
	vfs_iput(new_dir);

	return err;
}
