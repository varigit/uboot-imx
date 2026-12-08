// SPDX-License-Identifier: GPL-2.0+
/*
 * Copyright (C) 2023-2026 Variscite Ltd.
 */

#include <command.h>
#include <dm.h>
#include <i2c.h>
#include <asm/io.h>
#include <cpu_func.h>
#include <u-boot/crc.h>
#include <asm/arch-imx9/ddr.h>
#include <ctype.h>

#ifdef CONFIG_SCMI_FIRMWARE
#include <scmi_agent.h>
#include <scmi_protocols.h>
#include <scmi_nxp_protocols.h>
#endif

#include "imx9_eeprom.h"

struct mx9_ddr_adjust {
	const char *name;
	struct dram_cfg_param *cfg_param;
	unsigned int cfg_num;
};

#ifdef CONFIG_TARGET_IMX93_VAR_SOM
static int var_eeprom_get_dev(struct udevice **devp)
{
	int ret;
	struct udevice *bus;

	ret = uclass_get_device_by_name(UCLASS_I2C, VAR_SOM_EEPROM_I2C_NAME, &bus);
	if (ret) {
		debug("%s: No EEPROM I2C bus '%s'\n", __func__, VAR_SOM_EEPROM_I2C_NAME);
		return ret;
	}

	ret = dm_i2c_probe(bus, VAR_SOM_EEPROM_I2C_ADDR, 0, devp);
	if (ret) {
		debug("%s: I2C EEPROM probe failed\n", __func__);
		return ret;
	}

	i2c_set_chip_offset_len(*devp, 1);
	i2c_set_chip_addr_offset_mask(*devp, 1);

	return 0;
}
#endif

#if defined(CONFIG_TARGET_IMX95_VAR_DART) && defined(CONFIG_SCMI_FIRMWARE)
#define SCMI_EEPROM_XFER_CMD 		0x1a /* COMMAND_MISC_EEPROM_XFER defined by Variscite in the imx-sm sources */
#define SCMI_EEPROM_XFER_DIR_RD		0
#define SCMI_EEPROM_XFER_MAX_SIZE 	64

typedef struct {
	u32 dir;
	u32 offset;
	u32 len;
	u8 buffer[SCMI_EEPROM_XFER_MAX_SIZE];
} scmi_eeprom_xfer_in_t;

typedef struct {
	s32 status;
	u32 len;
	u8 buffer[SCMI_EEPROM_XFER_MAX_SIZE];
} scmi_eeprom_xfer_out_t;

static int var_scmi_eeprom_read(u8 *buf, u32 size)
{
	struct udevice *dev;
	int ret;
	int offset = 0;

	ret = uclass_get_device_by_name(UCLASS_CLK, "protocol@14", &dev);
	if (ret)
		return ret;

	while (size) {
		scmi_eeprom_xfer_in_t xfer_in = {
			.dir = SCMI_EEPROM_XFER_DIR_RD,
			.offset = offset,
			.len = size > SCMI_EEPROM_XFER_MAX_SIZE ?
				SCMI_EEPROM_XFER_MAX_SIZE : size,
			.buffer = {0},
		};

		scmi_eeprom_xfer_out_t xfer_out = {
			.status = 0,
			.len = 0,
			.buffer = {0},
		};

		struct scmi_msg msg = SCMI_MSG_IN(SCMI_PROTOCOL_ID_IMX_MISC,
						  SCMI_EEPROM_XFER_CMD,
						  xfer_in, xfer_out);

		ret = devm_scmi_process_msg(dev, &msg);

		if (ret)
			return ret;

		if (xfer_out.status) {
			debug("%s: EEPROM SCMI command failed (status=%d)\n", __func__, xfer_out.status);
			return scmi_to_linux_errno(xfer_out.status);
		}

		memcpy(buf, xfer_out.buffer, xfer_out.len);
		buf += xfer_out.len;
		size -= xfer_out.len;
		offset += xfer_out.len;
	}

	return 0;
}
#endif

int var_eeprom_read_header(struct var_eeprom *e)
{
	int ret;
#ifdef CONFIG_TARGET_IMX93_VAR_SOM
	struct udevice *dev;

	ret = var_eeprom_get_dev(&dev);
	if (ret) {
		debug("%s: Failed to detect I2C EEPROM\n", __func__);
		return ret;
	}

	/* Read EEPROM header to memory */
	ret = dm_i2c_read(dev, 0, (void *)e, sizeof(*e));
	if (ret) {
		debug("%s: EEPROM read failed, ret=%d\n", __func__, ret);
		return ret;
	}
#elif defined(CONFIG_TARGET_IMX95_VAR_DART) && defined(CONFIG_SCMI_FIRMWARE)
	debug("%s: Calling SCMI to read EEPROM\n", __func__);
	ret = var_scmi_eeprom_read((u8 *)e, sizeof(*e));
	if (ret) {
		printf("%s: SCMI EEPROM read failed, ret=%d\n", __func__, ret);
		return ret;
	}
#endif

	return 0;
}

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

	*size = (ep->dramsize * 128UL) << 20;
	return 0;
}

#ifndef CONFIG_SPL_BUILD
void var_eeprom_print_prod_info(struct var_eeprom *ep)
{
	flush_dcache_all();

	if (!var_eeprom_is_valid(ep))
		return;

#ifdef CONFIG_TARGET_IMX93_VAR_SOM
	if (of_machine_is_compatible("variscite,imx93-var-dart"))
		printf("\nPart number: VSM-DT93-%.*s\n", (int)sizeof(ep->partnum), ep->partnum);
	else
		printf("\nPart number: VSM-MX93-%.*s\n", (int)sizeof(ep->partnum), ep->partnum);
#else /* CONFIG_TARGET_IMX95_VAR_DART */
	printf("\nPart number: VSM-DT95-%.*s\n", (int)sizeof(ep->partnum), ep->partnum);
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
	printf("SOM revision: %ld.%ld\n", SOMREV_MAJOR(ep->somrev), SOMREV_MINOR(ep->somrev));
	printf("DRAM PN: VIC-%04d\n", ep->ddr_vic);
	debug("DRAM size: %d GiB\n\n", (ep->dramsize * 128) / 1024);
}
#endif

#if defined(CONFIG_SPL_BUILD) && defined(CONFIG_TARGET_IMX93_VAR_SOM)
static int var_eeprom_crc32(struct var_eeprom *ep, const uint32_t offset,
			    const uint32_t len, uint32_t *crc32_val)
{
	uint32_t i;
	struct udevice *dev;
	int ret;

	/* No data in EEPROM - return -1 */
	if (!var_eeprom_is_valid(ep))
		return -1;

	ret = var_eeprom_get_dev(&dev);
	if (ret) {
		debug("%s: Failed 2 to detect I2C EEPROM\n", __func__);
		return ret;
	}

	*crc32_val = crc32(0, NULL, 0);

	for (i = 0; i < len; i++) {
		uint8_t data;

		dm_i2c_read(dev, offset + i, &data, 1);
		*crc32_val = crc32(*crc32_val, &data, 1);
	}

	debug("%s: crc32=0x%08x (offset=%d len=%d)\n", __func__, *crc32_val, offset, len);

	return 0;
}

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
static void adjust_dram_table(u16 adj_table_offset, u16 adj_table_size,
			      struct dram_cfg_param *table, u16 table_size)
{
	int i, j = 0;
	u16 off = adj_table_offset;
	struct dram_cfg_param adj_table_row;
	int ret;
	struct udevice *dev;

	/* Get EEPROM device */
	ret = var_eeprom_get_dev(&dev);
	if (ret) {
		debug("%s: Failed to detect I2C EEPROM\n", __func__);
		return;
	}

	/* Iterate over adjustment table */
	for (i = 0; i < adj_table_size; i++) {
		/* Read next entry from adjustment table */
		dm_i2c_read(dev, off, (uint8_t *)&adj_table_row, sizeof(adj_table_row));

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
	u16 adj_table_size[DRAM_TABLE_NUM];
	u32 ddr_crc32, ddr_adjust_bytes = 0;

	/* Aligned with Variscite SoM EEPROM DDR Adjust Tables */
	struct mx9_ddr_adjust mx9_adjust_table[] = {
		{ .name = "DDRC",
		  .cfg_param = d->ddrc_cfg,
		  .cfg_num = d->ddrc_cfg_num },
		{ .name = "DDR PHY",
		  .cfg_param = d->ddrphy_cfg,
		  .cfg_num = d->ddrphy_cfg_num },
		{ .name = "PIE",
		  .cfg_param = d->ddrphy_pie,
		  .cfg_num = d->ddrphy_pie_num },
		{ .name = "FSP_CFG[0].ddrc_cfg",
		  .cfg_param = d->fsp_cfg[0].ddrc_cfg,
		  .cfg_num =  ARRAY_SIZE(d->fsp_cfg[0].ddrc_cfg)},
		{ .name = "FSP_CFG[0].mr_cfg",
		  .cfg_param = d->fsp_cfg[0].mr_cfg,
		  .cfg_num =  ARRAY_SIZE(d->fsp_cfg[0].mr_cfg)},
		{ .name = "FSP_CFG[1].ddrc_cfg",
		  .cfg_param = d->fsp_cfg[1].ddrc_cfg,
		  .cfg_num =  ARRAY_SIZE(d->fsp_cfg[1].ddrc_cfg)},
		{ .name = "FSP_CFG[1].mr_cfg",
		  .cfg_param = d->fsp_cfg[1].mr_cfg,
		  .cfg_num =  ARRAY_SIZE(d->fsp_cfg[1].mr_cfg)},
		{ .name = "FSP_CFG[2].ddrc_cfg",
		  .cfg_param = d->fsp_cfg[2].ddrc_cfg,
		  .cfg_num =  ARRAY_SIZE(d->fsp_cfg[2].ddrc_cfg)},
		{ .name = "FSP_CFG[2].mr_cfg",
		  .cfg_param = d->fsp_cfg[2].mr_cfg,
		  .cfg_num =  ARRAY_SIZE(d->fsp_cfg[2].mr_cfg)},
		{ .name = "FSP0",
		  .cfg_param = d->fsp_msg[0].fsp_cfg,
		  .cfg_num = d->fsp_msg[0].fsp_cfg_num },
		{ .name = "FSP0 2D",
		  .cfg_param = d->fsp_msg[3].fsp_cfg,
		  .cfg_num = d->fsp_msg[3].fsp_cfg_num },
		{ .name = "FSP1",
		  .cfg_param = d->fsp_msg[1].fsp_cfg,
		  .cfg_num = d->fsp_msg[1].fsp_cfg_num },
		{ .name = "FSP2",
		  .cfg_param = d->fsp_msg[2].fsp_cfg,
		  .cfg_num = d->fsp_msg[2].fsp_cfg_num },
		{ .name = NULL },
	};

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
	for (i = 0; i < DRAM_TABLE_NUM && ep->off[i + 1] != 0; i++) {
		adj_table_size[i] = (ep->off[i + 1] - ep->off[i]) /
				(sizeof(struct dram_cfg_param));

		/* Calculate the total size of the ddr adjust tables */
		ddr_adjust_bytes += ep->off[i + 1] - ep->off[i];
	}

	debug("\nSizes table\n");
	for (i = 0; i < DRAM_TABLE_NUM; i++)
		debug("sizes[%d]=%d\n", i, adj_table_size[i]);

	/* Calculate DDR Adjust table CRC32 */
	if (var_eeprom_crc32(ep, ep->off[0], ddr_adjust_bytes, &ddr_crc32)) {
		printf("%s: Error: DDR adjust table crc calculation failed\n", __func__);
		return;
	}

	/* Verify DDR Adjust table CRC32 */
	if (ddr_crc32 != ep->ddr_crc32) {
		printf("%s: Error: DDR adjust table invalid CRC eeprom=0x%08x, calculated=0x%08x, len=%d\n",
		       __func__, ep->ddr_crc32, ddr_crc32, ddr_adjust_bytes);
		return;
	}

	debug("crc32: eeprom=0x%08x, calculated=0x%08x, len=%d\n",
	      ep->ddr_crc32, ddr_crc32, ddr_adjust_bytes);

	/* Adjust all DDR Tables */
	for (i = 0; mx9_adjust_table[i].name != NULL; i++) {
		debug("\nAdjusting %s table: offset=%d, count=%d\n",
		      mx9_adjust_table[i].name, ep->off[i], adj_table_size[i]);
		adjust_dram_table(ep->off[i], adj_table_size[i],
				  mx9_adjust_table[i].cfg_param, mx9_adjust_table[i].cfg_num);
	}

	/* Adjust FSP rates and PLL bypass */
	for (i = 0; i < NUM_FSPS; i++) {
		debug("\nAdjusting fsp_msg[%d].drate to %d\n", i, ep->fsp_drate[i]);
		d->fsp_msg[i].drate = ep->fsp_drate[i];
		d->fsp_table[i] = ep->fsp_drate[i];

		if (i == 0) {
			/* Last FSP is also for the primary frequency (2d version) */
			d->fsp_table[NUM_FSPS] = ep->fsp_drate[0];
		}

		if (ep->fsp_bypass & (1 << i))
			d->fsp_cfg[i].bypass = 1;
		else
			d->fsp_cfg[i].bypass = 0;

		debug("\nAdjusting fsp_cfg[%d].bypass to %d\n", i, d->fsp_cfg[i].bypass);
	}
}
#endif

int var_carrier_eeprom_read(const char *bus_name, int addr, struct var_carrier_eeprom *ep)
{
	int ret;
	struct udevice *bus;
	struct udevice *dev;

	ret = uclass_get_device_by_name(UCLASS_I2C, bus_name, &bus);
	if (ret) {
		debug("%s: No bus '%s'\n", __func__, bus_name);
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
 * If the value from EEPROM can't be read, return a default
 * string representing the the current carrier board name.
 * If the module is a DART, then return Sonata as default.
 */
void var_carrier_eeprom_get_revision(struct var_carrier_eeprom *ep,
				     char *rev, size_t size, int som_type)
{
	if (var_carrier_eeprom_is_valid(ep)) {
		snprintf(rev, size, "%.*s", (int)sizeof(ep->carrier_rev),
			 (const char *)ep->carrier_rev);
	} else { /* Default values if EEPROM can't be read */
		if (som_type == VAR_DART)
			snprintf(rev, size, "%s", "sonata");
		else
			snprintf(rev, size, "%s", "symphony");
	}
}

/* Returns carrier board name string via 'carrier_rev' argument.
 * It removes rev number from carrier_rev string, copies it to
 * carrier_name and selects its full name
 */
int var_carrier_eeprom_get_name(struct var_carrier_eeprom *ep,
				char *name, int som_type)
{
	char carrier_rev[CARRIER_REV_LEN] = {0};
	int len = 0;

	var_carrier_eeprom_get_revision(ep, carrier_rev,
					sizeof(carrier_rev),
					som_type);

	if (carrier_rev[0] == '\0') {
		return -1;
	}

	len = strlen(carrier_rev);

	while (len > 0 && !isalpha(carrier_rev[len])) {
		len--;
	}

	len++;

	strncpy(name, carrier_rev, len);
	name[len] = '\0';

	if (!strcmp(name, "dt8m"))
		strcpy(name, "dt8mcustomboard");
	else if (!strcmp(name, "sym"))
		strcpy(name, "symphony");
	else if (!strcmp(name, "sonata"))
		strcpy(name, "sonata");

	return len;
}
