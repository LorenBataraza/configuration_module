/* SPDX-License-Identifier: GPL-2.0 */
#ifndef AXI_HUB_CSR_H
#define AXI_HUB_CSR_H

#include <linux/types.h>

/**
 * struct csr_field - describe un campo de bits en el espacio de registros del axi_hub
 *
 * @group:   nombre del subdirectorio sysfs  (ej. "trig0")
 * @name:    nombre del archivo sysfs        (ej. "lvl_data")
 * @is_cfg:  true  → región CFG (0x40000000), lectura/escritura
 *           false → región STS (0x41000000), sólo lectura
 * @bit_lo:  posición del bit menos significativo en el bus cfg_data/sts_data
 * @bit_hi:  posición del bit más  significativo (inclusive)
 *
 * RESTRICCIÓN: bit_lo/32 == bit_hi/32
 * El campo debe caber íntegramente en una sola palabra de 32 bits.
 * El driver verifica esto en probe() y rechaza el módulo si se viola.
 */
struct csr_field {
	const char   *group;
	const char   *name;
	bool          is_cfg;
	unsigned int  bit_lo;
	unsigned int  bit_hi;
};

/*
 * Tabla de campos — editá este archivo para agregar/quitar registros.
 * El driver crea automáticamente la estructura de directorios sysfs
 * a partir de esta tabla al hacer insmod.
 *
 * Ejemplo resultante en sysfs:
 *   /sys/bus/platform/devices/40000000.axi_hub/
 *       scope/areset
 *       scope/run_flag
 *       scope/pol_data
 *       scope/pre_data
 *       scope/tot_data
 *       writer/min_address
 *       trig0/mask_data
 *       trig0/lvl_data
 *       axi_rate/cfg_data
 */
static const struct csr_field csr_fields[] = {
	/* group        name            cfg    bit_lo  bit_hi */
	{ "scope",    "areset",        true,    0,    0   },
	{ "scope",    "run_flag",      true,    1,    1   },
	{ "scope",    "pol_data",      true,   16,   16   },
	{ "writer",   "min_address",   true,   32,   63   },
	{ "trig0",    "mask_data",     true,   64,   79   },
	{ "trig0",    "lvl_data",      true,   80,   95   },
	{ "scope",    "pre_data",      true,   96,  127   },
	{ "scope",    "tot_data",      true,  128,  159   },
	{ "axi_rate", "cfg_data",      true,  160,  175   },
};

#define CSR_NFIELDS ARRAY_SIZE(csr_fields)

#endif /* AXI_HUB_CSR_H */
