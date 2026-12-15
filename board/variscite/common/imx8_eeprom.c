// SPDX-License-Identifier: GPL-2.0+
/*
 * Copyright (C) 2018-2025 Variscite Ltd.
 */

#include <common.h>
#include <command.h>
#include <dm.h>
#include <i2c.h>
#include <asm/io.h>
#include <cpu_func.h>
#include <u-boot/crc.h>
#include <ctype.h>     /* isalpha */

#ifdef CONFIG_ARCH_IMX8M
#include <asm/arch-imx8m/ddr.h>
#endif

#ifdef CONFIG_ARCH_IMX8
#include <firmware/imx/sci/sci.h>
#endif

#include "imx8_eeprom.h"

#ifdef CONFIG_ARCH_IMX8

#define CTL_CODE(function, method) ((4 << 16) | ((function) << 2) | (method))

#define METHOD_BUFFERED		0
#define METHOD_NEITHER		3

#define SOMINFO_READ_EEPROM	CTL_CODE(2100, METHOD_BUFFERED)
#define SOMINFO_WRITE_EEPROM	CTL_CODE(2101, METHOD_BUFFERED)

static int var_scu_eeprom_read(u8 *buf, u32 size)
{
	int ret;
	u32 cmd = SOMINFO_READ_EEPROM;

	/* Send command to SC firmware */
	memset(buf, 0, size);
	flush_dcache_all();
	invalidate_icache_all();
	ret = sc_misc_board_ioctl(-1, &cmd, (u32 *)&buf, &size);
	flush_dcache_all();
	invalidate_icache_all();

	return ret;
}

int var_scu_eeprom_read_header(struct var_eeprom *e)
{
	int ret;

	ret = var_scu_eeprom_read((uint8_t *)e, sizeof(*e));
	if (ret) {
		debug("%s: SCU EEPROM read failed\n", __func__);
		return ret;
	}

	return 0;
}
#endif /* ARCH_IMX8 */

#if CONFIG_IS_ENABLED(DM_I2C)
static int var_eeprom_get_dev(struct udevice **devp)
{
	int ret;
	struct udevice *bus;

	ret = uclass_get_device_by_seq(UCLASS_I2C, VAR_EEPROM_I2C_BUS, &bus);
	if (ret) {
		debug("%s: No EEPROM I2C bus %d\n", __func__, VAR_EEPROM_I2C_BUS);
		return ret;
	}

	ret = dm_i2c_probe(bus, VAR_EEPROM_I2C_ADDR, 0, devp);
	if (ret) {
		debug("%s: I2C EEPROM probe failed\n", __func__);
		return ret;
	}

	return 0;
}

int var_eeprom_read_header(struct var_eeprom *e)
{
	int ret;
	struct udevice *dev;

	ret = var_eeprom_get_dev(&dev);
	if (ret) {
#ifdef CONFIG_ARCH_IMX8
		debug("%s: calling SCU to read EEPROM\n", __func__);
		return var_scu_eeprom_read_header(e);
#else
		debug("%s: Failed to detect I2C EEPROM\n", __func__);
		return ret;
#endif
	}

	/* Read EEPROM header to memory */
	ret = dm_i2c_read(dev, 0, (void *)e, sizeof(*e));
	if (ret) {
		debug("%s: EEPROM read failed, ret=%d\n", __func__, ret);
		return ret;
	}

	return 0;
}
#else
int var_eeprom_read_header(struct var_eeprom *e)
{
	int ret;

	/* Probe EEPROM */
	i2c_set_bus_num(VAR_EEPROM_I2C_BUS);
	ret = i2c_probe(VAR_EEPROM_I2C_ADDR);
	if (ret) {
#ifdef CONFIG_ARCH_IMX8
		debug("%s: calling SCU to read EEPROM\n", __func__);
		return var_scu_eeprom_read_header(e);
#else
		debug("%s: I2C EEPROM probe failed\n", __func__);
		return ret;
#endif
	}

	/* Read EEPROM header to memory */
	ret = i2c_read(VAR_EEPROM_I2C_ADDR, 0, 1, (uint8_t *)e, sizeof(*e));
	if (ret) {
		debug("%s: EEPROM read failed ret=%d\n", __func__, ret);
		return ret;
	}

	return 0;
}
#endif /* CONFIG_DM_I2C */

int var_eeprom_get_mac(struct var_eeprom *ep, u8 *mac)
{
	flush_dcache_all();
	if (!var_eeprom_is_valid(ep))
		return -1;

	memcpy(mac, ep->mac, sizeof(ep->mac));

	return 0;
}

int var_eeprom_get_dram_size(struct var_eeprom *ep, phys_size_t *size)
{
	/* No data in EEPROM - return default DRAM size */
	if (!var_eeprom_is_valid(ep)) {
		*size = DEFAULT_SDRAM_SIZE;
		return 0;
	}

	if (ep->version == 1)
		*size = (ep->dramsize * 1024UL) << 20;
	else
		*size = (ep->dramsize * 128UL) << 20;

	return 0;
}

int var_eeprom_get_storage(struct var_eeprom *ep, int *storage)
{
	/* No data in EEPROM - return default DRAM size */
	if (!var_eeprom_is_valid(ep)) {
		*storage = SOM_STORAGE_EMMC;
		return 0;
	}

	if (ep->features & VAR_EEPROM_F_NAND)
		*storage = SOM_STORAGE_NAND;
	else
		*storage = SOM_STORAGE_EMMC;

	return 0;
}

#ifndef CONFIG_SPL_BUILD
void var_eeprom_print_prod_info(struct var_eeprom *ep)
{
	u8 partnum[8] = {0};
	u8 somrev = ep->somrev;

	flush_dcache_all();

	if (!var_eeprom_is_valid(ep))
		return;

	/* Read first part of P/N  */
	memcpy(partnum, ep->partnum, sizeof(ep->partnum));

	/* Read second part of P/N  */
	if (ep->version >= 3)
		memcpy(partnum + sizeof(ep->partnum), ep->partnum2, sizeof(ep->partnum2));

#ifdef CONFIG_TARGET_IMX8MQ_VAR_DART
	printf("\nPart number: VSM-DT8M-%.*s\n", (int)sizeof(partnum), partnum);
#elif CONFIG_TARGET_IMX8MM_VAR_DART
	if (of_machine_is_compatible("variscite,imx8mm-var-dart"))
		printf("\nPart number: VSM-DT8MM-%.*s\n", (int)sizeof(partnum), partnum);
	else
		printf("\nPart number: VSM-MX8MM-%.*s\n", (int)sizeof(partnum), partnum);
#elif CONFIG_TARGET_IMX8MN_VAR_SOM
	printf("\nPart number: VSM-MX8MN-%.*s\n", (int)sizeof(partnum), partnum);
#elif CONFIG_TARGET_IMX8MP_VAR_DART
	if (of_machine_is_compatible("variscite,imx8mp-var-dart"))
		printf("\nPart number: VSM-DT8MP-%.*s\n", (int)sizeof(partnum), partnum);
	else if (of_machine_is_compatible("variscite,imx8mp-var-som"))
		printf("\nPart number: VSM-MX8MP-%.*s\n", (int)sizeof(partnum), partnum);
	else
		printf("\nPart number: VSM-SC8MP-%.*s\n", (int)sizeof(partnum), partnum);

#elif CONFIG_TARGET_IMX8QXP_VAR_SOM
	printf("\nPart number: VSM-MX8X-%.*s\n", (int)sizeof(partnum), partnum);
#elif CONFIG_TARGET_IMX8QM_VAR_SOM
	if (of_machine_is_compatible("variscite,imx8qm-var-spear"))
		printf("\nPart number: VSM-SP8-%.*s\n", (int)sizeof(partnum), partnum);
	else
		printf("\nPart number: VSM-MX8-%.*s\n", (int)sizeof(partnum), partnum);
#endif

	printf("Assembly: AS%.*s\n", (int)sizeof(ep->assembly), (char *)ep->assembly);

	printf("Production date: %.*s %.*s %.*s\n",
	       4, /* YYYY */
	       (char *)ep->date,
	       3, /* MMM */
	       ((char *)ep->date) + 4,
	       2, /* DD */
	       ((char *)ep->date) + 4 + 3);

	printf("Serial Number: %02x:%02x:%02x:%02x:%02x:%02x\n",
	       ep->mac[0], ep->mac[1], ep->mac[2], ep->mac[3], ep->mac[4], ep->mac[5]);

	debug("EEPROM version: 0x%x\n", ep->version);
	debug("SOM features: 0x%x\n", ep->features);
	if (ep->version >= VAR_EEPROM_VER_FEATURES2)
		debug("SOM features 2: 0x%x\n", ep->features2);
#ifdef CONFIG_TARGET_IMX8QM_VAR_SOM
	/* On i.MX8 QM SOMs, bit 6 of somrev is used as SPEAR flag and
	 * must be ignored/clear when printing the SOM revision.
	 */
	somrev &= ~BIT(6);
#endif
	printf("SOM revision: %ld.%ld\n", SOMREV_MAJOR(somrev), SOMREV_MINOR(somrev));

	if (ep->version == 1)
		debug("DRAM size: %d GiB\n\n", ep->dramsize);
	else
		debug("DRAM size: %d MiB\n\n", ep->dramsize * 128);
}
#endif

#if defined(CONFIG_ARCH_IMX8M) && defined(CONFIG_SPL_BUILD)
/*
 * Modify DRAM table based on adjustment table in EEPROM
 *
 * Assumption: register addresses in the adjustment table
 * follow the order of register addresses in the original table
 *
 * @adj_table_offset - offset of adjustment table from start of EEPROM
 * @adj_table_size   - number of rows in adjustment table
 * @table            - pointer to DDR table
 * @table_size       - number of rows in DDR table
 */
static void adjust_dram_table(u8 adj_table_offset, u8 adj_table_size,
			      struct dram_cfg_param *table, unsigned int table_size)
{
	unsigned int i, j = 0;
	u8 off = adj_table_offset;
	struct dram_cfg_param adj_table_row;
	int ret;
#if CONFIG_IS_ENABLED(DM_I2C)
	struct udevice *dev;

	/* Get EEPROM device */
	ret = var_eeprom_get_dev(&dev);
	if (ret) {
		debug("%s: Failed to detect I2C EEPROM\n", __func__);
		return;
	}
# else
	/* Probe EEPROM */
	i2c_set_bus_num(VAR_EEPROM_I2C_BUS);
	ret = i2c_probe(VAR_EEPROM_I2C_ADDR);
	if (ret) {
		debug("%s: I2C EEPROM probe failed\n", __func__);
		return;
	}
#endif
	/* Iterate over adjustment table */
	for (i = 0; i < adj_table_size; i++) {
#if CONFIG_IS_ENABLED(DM_I2C)
		/* Read next entry from adjustment table */
		dm_i2c_read(dev, off, (uint8_t *)&adj_table_row, sizeof(adj_table_row));
#else
		i2c_read(VAR_EEPROM_I2C_ADDR, off, 1,
			 (uint8_t *)&adj_table_row, sizeof(adj_table_row));
#endif
		/* Iterate over DDR table and adjust it */
		for (; j < table_size; j++) {
			if (table[j].reg == adj_table_row.reg) {
				debug("Adjusting reg=0x%x val=0x%x\n",
				      adj_table_row.reg, adj_table_row.val);
				table[j].val = adj_table_row.val;
				break;
			}
		}

		off += sizeof(adj_table_row);
	}
}

/*
 * Modify DRAM tables based on adjustment tables in EEPROM
 *
 * @e - pointer to EEPROM header structure
 * @d - pointer to DRAM configuration structure
 */
void var_eeprom_adjust_dram(struct var_eeprom *ep, struct dram_timing_info *d)
{
	int i;
	int *idx_map;
	u8 adj_table_size[DRAM_TABLE_NUM];

	/* Indices of fsp tables in the offset table */
	int b0_idx_map[] = {3, 4, 6};
	int b1_idx_map[] = {3, 4, 5, 6};

	if (!var_eeprom_is_valid(ep))
		return;

	/* Check EEPROM version - only version 2+ has DDR adjustment tables */
	if (ep->version < 2) {
		debug("EEPROM version is %d\n", ep->version);
		return;
	}

	debug("EEPROM offset table\n");
	for (i = 0; i < DRAM_TABLE_NUM + 1; i++)
		debug("off[%d]=%d\n", i, ep->off[i]);

	/* Calculate DRAM adjustment table sizes */
	for (i = 0; i < DRAM_TABLE_NUM; i++)
		adj_table_size[i] = (ep->off[i + 1] - ep->off[i]) /
				(sizeof(struct dram_cfg_param));

	debug("\nSizes table\n");
	for (i = 0; i < DRAM_TABLE_NUM; i++)
		debug("sizes[%d]=%d\n", i, adj_table_size[i]);

	/* Adjust DRAM controller configuration table */
	debug("\nAdjusting DDRC table: offset=%d, count=%d\n",
	      ep->off[0], adj_table_size[0]);
	adjust_dram_table(ep->off[0], adj_table_size[0], d->ddrc_cfg, d->ddrc_cfg_num);

	/* Adjust DDR PHY configuration table */
	debug("\nAdjusting DDR PHY CFG table: offset=%d, count=%d\n",
	      ep->off[1], adj_table_size[1]);
	adjust_dram_table(ep->off[1], adj_table_size[1], d->ddrphy_cfg, d->ddrphy_cfg_num);

	/* Adjust DDR PHY PIE table */
	debug("\nAdjusting DDR PHY PIE table: offset=%d, count=%d\n",
	      ep->off[2], adj_table_size[2]);
	adjust_dram_table(ep->off[2], adj_table_size[2], d->ddrphy_pie, d->ddrphy_pie_num);

	/* Adjust FSP configuration tables
	 * i.MX8M B0 has 3 tables, i.MX8M B1 and i.MX8M Mini have 4 tables
	 */
	idx_map = (d->fsp_msg_num == 4) ? b1_idx_map : b0_idx_map;
	for (i = 0; i < d->fsp_msg_num; i++) {
		int j = idx_map[i];

		debug("\nAdjusting FSP table %d: offset=%d, count=%d\n",
		      i, ep->off[j], adj_table_size[j]);

		adjust_dram_table(ep->off[j], adj_table_size[j],
				  d->fsp_msg[i].fsp_cfg, d->fsp_msg[i].fsp_cfg_num);
	}
}

/*
 * var_eeprom_apply_dram_fixup - Apply DRAM configuration fixups for EEPROM data.
 *
 * @fixup_regs: Pointer to an array of fixup parameters, each containing a register
 *              address, an expected old value, and a new value to update.
 *              The array must be terminated with an entry where reg is 0.
 * @table:      Pointer to an array of DRAM configuration parameters, where each
 *              entry consists of a register address and its value.
 * @table_size: The number of entries in the DRAM configuration table.
 *
 *
 * The EEPROM contains a diff that should be applied to the default DDR
 * timing configuration to support different DDR part numbers.
 *
 * Sometimes NXP's DDR tool updates a DDR property that was already written to
 * the EEPROM. This function can be used to "fixup" known register / value
 * pairs to the correct value.
 *
 * This function iterates over the fixup_regs array and applies the specified
 * fixups to the provided DRAM configuration table. For each register listed in
 * fixup_regs, if the old value matches the current value in the table, the
 * value is updated to the new value provided.
 */
void var_eeprom_apply_dram_fixup(struct var_eeprom *ep, struct dram_fixup_param *fixup_regs,
			    struct dram_cfg_param *table, int table_size)
{
	struct dram_fixup_param *fixup = fixup_regs;
	int i;

	debug("%s: Applying fixups\n", __func__);

	for (; fixup->dramsize != 0; fixup++) {
		/* Skip fixups that are not for the memory size assembled on the som */
		if (fixup->dramsize != (ep->dramsize * 128))
			continue;

		/* Apply fixups */
		for (i = 0; i < table_size; i++) {
			if (table[i].reg == fixup->reg && table[i].val == fixup->old_val) {
				debug("%s: Updating 0x%08x: 0x%08x -> 0x%08x\n",
					__func__, fixup->reg, fixup->old_val, fixup->new_val);
				table[i].val = fixup->new_val;
				break;
			}
		}
	}
}
#endif

#if CONFIG_IS_ENABLED(DM_I2C)
int var_carrier_eeprom_read(int bus_no, int addr, struct var_carrier_eeprom *ep)
{
	int ret;
	struct udevice *bus;
	struct udevice *dev;

	ret = uclass_get_device_by_seq(UCLASS_I2C, bus_no, &bus);
	if (ret) {
		debug("%s: No bus %d\n", __func__, bus_no);
		return ret;
	}

	ret = dm_i2c_probe(bus, addr, 0, &dev);
	if (ret) {
		debug("%s: Carrier EEPROM I2C probe failed\n", __func__);
		return ret;
	}

	/* Read EEPROM to memory */
	ret = dm_i2c_read(dev, 0, (void *)ep, sizeof(*ep));
	if (ret) {
		debug("%s: Carrier EEPROM read failed, ret=%d\n", __func__, ret);
		return ret;
	}

	return 0;
}
#else
int var_carrier_eeprom_read(int bus_no, int addr, struct var_carrier_eeprom *ep)
{
	int ret;

	/* Probe EEPROM */
	i2c_set_bus_num(bus_no);
	ret = i2c_probe(addr);
	if (ret) {
		debug("%s: Carrier EEPROM probe failed\n", __func__);
		return ret;
	}

	/* Read EEPROM contents */
	ret = i2c_read(addr, 0, 1, (uint8_t *)ep, sizeof(*ep));
	if (ret) {
		debug("%s: Carrier EEPROM read failed ret=%d\n", __func__, ret);
		return ret;
	}

	return 0;
}
#endif

int var_carrier_eeprom_is_valid(struct var_carrier_eeprom *ep)
{
	u32 crc, crc_offset = offsetof(struct var_carrier_eeprom, crc);

	if (htons(ep->magic) != VAR_CARRIER_EEPROM_MAGIC) {
		debug("Invalid carrier EEPROM magic 0x%hx, expected 0x%hx\n",
		      htons(ep->magic), VAR_CARRIER_EEPROM_MAGIC);
		return 0;
	}

	if (ep->struct_ver < 1) {
		printf("Invalid carrier EEPROM version 0x%hx\n", ep->struct_ver);
		return 0;
	}

	if (ep->struct_ver == 1)
		return 1;

	/* Only EEPROM structure above version 1 has CRC field */
	crc = crc32(0, (void *)ep, crc_offset);

	if (crc != ep->crc) {
		printf("Carrier EEPROM CRC mismatch (%08x != %08x)\n",
		       crc, be32_to_cpu(ep->crc));
		return 0;
	}

	return 1;
}

/* Returns carrier board revision string via 'rev' argument.
 * For legacy carrier board revisions the "legacy" string is returned.
 * For new carrier board revisions the actual carrier revision is returned.
 * Symphony-Board 1.4 and below are legacy, 1.4a and above are new.
 * DT8MCustomBoard 1.4 and below are legacy, 2.0 and above are new.
 */
void var_carrier_eeprom_get_revision(struct var_carrier_eeprom *ep, char *rev, size_t size)
{
	if (var_carrier_eeprom_is_valid(ep))
		snprintf(rev, size, "%.*s", (int)sizeof(ep->carrier_rev),
			 (const char *)ep->carrier_rev);
	else
		snprintf(rev, size, "%s", "undefined");
}

/*
 * var_carrier_eeprom_get_name - get carrier board name for device tree
 * @ep: pointer to carrier EEPROM data structure
 * @name: buffer to store the carrier name (output)
 *
 * Reads the carrier revision from EEPROM and maps it to the corresponding
 * carrier name used as suffix in device tree filenames.
 *
 * Return: Length of the carrier name string on success, -1 on failure
 */
int var_carrier_eeprom_get_name(struct var_carrier_eeprom *ep, char *name)
{
	char carrier_rev[CARRIER_REV_LEN] = {0};

	var_carrier_eeprom_get_revision(ep, carrier_rev, sizeof(carrier_rev));

	if (carrier_rev[0] == '\0') {
		return -1;
	}

	const char *result = NULL;

	if (strstr(carrier_rev, "sonata"))
		result = "sonata";
	else if (strstr(carrier_rev, "dt8m"))
		result = "dt8mcustomboard";
	else if (strstr(carrier_rev, "sym-2"))
		result = "symphony";
	else if (strstr(carrier_rev, "sym-1"))
		result = "symphony-1.x";
	else if (strstr(carrier_rev, "echo"))
		result = "echo";
	else
		result = "undefined";

	strcpy(name, result);

	return strlen(result);
}
