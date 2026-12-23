#include <sys/stat.h>

#include "minix.h"

#define DIRECT_BLOCK(inode)			(((inode)->i_size + (inode)->i_sb->s_blocksize - 1) / (inode)->i_sb->s_blocksize)


/*
 * Free Minix direct blocks.
 */
static void minix_free_direct_blocks(struct inode *inode)
{
	struct minix_inode_info *minix_inode = minix_i(inode);
	int i;

	/* free direct blocks */
	for (i = DIRECT_BLOCK(inode); i < 7; i++) {
		if (i < 0)
			i = 0;

		/* free block */
		if (minix_inode->i_zone[i]) {
			minix_free_block(inode->i_sb, minix_inode->i_zone[i]);
			minix_inode->i_zone[i] = 0;
		}
	}
}

/*
 * Check if an indirect block is empty.
 */
static int minix_empty_indirect_block(struct super_block *sb, struct buffer_head *bh, int addr_per_block)
{
	int i;

	for (i = 0; i < addr_per_block; i++)
		if (minix_get_zone(sb, bh->b_data, i))
			return 0;

	return 1;
}

/*
 * Free Minix indirect blocks (level = 1 : single, 2 : double, 3 : triple indirect).
 */
static void minix_free_indirect_level(struct inode *inode, long offset, uint32_t *block, int addr_per_block, int level)
{
	struct super_block *sb = inode->i_sb;
	long keep, span, start, i;
	struct buffer_head *bh;
	uint32_t zone;

	if (!*block)
		return;

	/* number of file blocks addressed by each entry of this block */
	for (span = 1, i = 1; i < level; i++)
		span *= addr_per_block;

	/* number of file blocks to keep in this sub tree */
	keep = (long) DIRECT_BLOCK(inode) - offset;
	start = keep <= 0 ? 0 : keep / span;

	/* get block */
	bh = sb_bread(sb, *block);
	if (!bh)
		return;

	/* free all pointed blocks */
	for (i = start; i < addr_per_block; i++) {
		zone = minix_get_zone(sb, bh->b_data, i);
		if (!zone)
			continue;

		if (level == 1) {
			minix_free_block(sb, zone);
			zone = 0;
		} else {
			minix_free_indirect_level(inode, offset + i * span, &zone, addr_per_block, level - 1);
		}

		/* child freed : clear entry */
		if (!zone) {
			minix_set_zone(sb, bh->b_data, i, 0);
			bh->b_dirt = 1;
		}
	}

	/* indirect block not used anymore : free it */
	if (minix_empty_indirect_block(sb, bh, addr_per_block)) {
		brelse(bh);
		minix_free_block(sb, *block);
		minix_free_block(sb, *block);
		*block = 0;
		return;
	}

	/* release buffer */
	brelse(bh);
}

/*
 * Truncate a Minix inode.
 */
void minix_truncate(struct inode *inode)
{
	struct minix_inode_info *minix_inode = minix_i(inode);
	int addr_per_block;

	/* only allowed on regular files, directories and symbolic links */
	if (!inode || !(S_ISREG(inode->i_mode) || S_ISDIR(inode->i_mode) || S_ISLNK(inode->i_mode)))
		return;

	/* compute number of addressed per block */
	addr_per_block = minix_addr_per_block(inode->i_sb);

	/* free direct, indirect and double indirect blocks */
	minix_free_direct_blocks(inode);
	minix_free_indirect_level(inode, 7, &minix_inode->i_zone[7], addr_per_block, 1);
	minix_free_indirect_level(inode, 7 + addr_per_block, &minix_inode->i_zone[8], addr_per_block, 2);

	/* if Minix 2/3, free triple indirect blocks */
	if (minix_sb(inode->i_sb)->s_version != MINIX_V1)
		minix_free_indirect_level(inode, 7 + addr_per_block + (long) addr_per_block * addr_per_block, &minix_inode->i_zone[9], addr_per_block, 3);

	/* mark inode dirty */
	inode->i_mtime = inode->i_ctime = current_time();
	inode->i_dirt = 1;
}
