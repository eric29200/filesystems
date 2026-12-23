#include <time.h>

#include "isofs.h"

int isofs_num711(char *p)
{
	return *p & 0xFF;
}

int isofs_num721(char *p)
{
	return ((p[0] & 0xFF) | ((p[1] & 0xFF) << 8));
}

int isofs_num723(char *p)
{
	return isofs_num721(p);
}

uint32_t isofs_num731(char *p)
{
	return ((uint32_t) (p[0] & 0xFF)
		| ((uint32_t) (p[1] & 0xFF) << 8)
		| ((uint32_t) (p[2] & 0xFF) << 16)
		| ((uint32_t) (p[3] & 0xFF) << 24));
}

uint32_t isofs_num733(char *p)
{
	return isofs_num731(p);
}

time_t isofs_date(char *p)
{
	int monlen[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	int year, month, day, hour ,minute, second, tz;
	time_t crtime;
	int days, i;

	year = (unsigned char) p[0] - 70;
	month = (unsigned char) p[1];
	day = (unsigned char) p[2];
	hour = (unsigned char) p[3];
	minute = (unsigned char) p[4];
	second = (unsigned char) p[5];
	tz = (signed char) p[6];

	if (year < 0) {
		crtime = 0;
	} else {
		days = year * 365;
		if (year > 2)
			days += (year + 1) / 4;

		for (i = 1; i < month && i <= 12; i++)
			days += monlen[i-1];

		if (((year + 2) % 4) == 0 && month > 2)
			days++;

		days += day - 1;
		crtime = ((((time_t) days * 24 + hour) * 60 + minute) * 60) + second;

		/* timezone offset is unreliable on some disks */
		if (-48 <= tz && tz <= 52)
			crtime -= tz * 15 * 60;
	}

	return crtime;
}

/*
 * Get parent inode number.
 */
ino_t isofs_parent_ino(struct inode *inode)
{
	if (isofs_sb(inode->i_sb)->s_firstdatazone != inode->i_ino)
		return isofs_i(inode)->i_backlink;

	return inode->i_ino;
}

/*
 * Translate a ISOFS name.
 */
int isofs_name_translate(char *old, size_t old_len, char *new)
{
	int i, c;

	for (i = 0; i < old_len; i++) {
		c = old[i];

		/* end of name */
		if (!c)
			break;

		/* lower case */
		if (c >= 'A' && c <= 'Z')
			c |= 0x20;

		/* remove trailing ".;1" */
		if (c == '.' && i == old_len - 3 && old[i + 1] == ';' && old[i + 2] == '1')
			break;

		/* remove trailing ";1" */
		if (c == ';' && i == old_len - 2 && old[i + 1] == '1')
			break;

		/* convert remaining ';' to '.' */
		if (c == ';')
			c = '.';

		/* convert */
		new[i] = c;
	}

	return i;
}

