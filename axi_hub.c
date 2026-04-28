// SPDX-License-Identifier: GPL-2.0
/*
 * axi_hub.c — driver sysfs para el módulo axi_hub en Zynq-7000
 *
 * Expose CRS registers via:
 *   /sys/bus/platform/devices/40000000.axi_hub/<group>/<field>
 *
 * Use:
 *   cat /sys/bus/platform/devices/40000000.axi_hub/trig0/lvl_data
 *   echo 32768 > /sys/bus/platform/devices/40000000.axi_hub/trig0/lvl_data
 *
 */

#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/io.h>
#include <linux/slab.h>
#include <linux/sysfs.h>
#include <linux/string.h>
#include "axi_hub_csr.h"

/* =========================================================================
 * Estructuras de datos privadas
 * ========================================================================= */

struct axi_hub_priv {
	void __iomem            *cfg_base;
	void __iomem            *sts_base;
	struct device           *dev;
	struct csr_attr         *csr_attrs;     /* array[CSR_NFIELDS]         */
	struct attribute_group **sysfs_groups;  /* array[ngroups+1], con NULL */
	int                      ngroups;
};

/*
 * Extiende device_attribute para llevar el contexto del campo sin
 * usar variables globales. Se recupera con container_of en show/store.
 */
struct csr_attr {
	struct device_attribute  dev_attr;
	const struct csr_field  *field;
	struct axi_hub_priv     *priv;
};

#define to_csr_attr(x)  container_of((x), struct csr_attr, dev_attr)

/* =========================================================================
 * Acceso a registros
 *
 * Cada campo está descripto por (bit_lo, bit_hi) en el bus de 1024 bits.
 * El bus se divide en palabras de 32 bits. Para el campo f:
 *
 *   word_index = bit_lo / 32
 *   word_offset = bit_lo % 32
 *   ancho = bit_hi - bit_lo + 1
 *   dirección física = base + word_index * 4
 *
 * Read:  leer la palabra, desplazar y enmascarar.
 * Write: leer-modificar-escribir (RMW) para no pisar otros campos
 *        en la misma palabra de 32 bits.
 * ========================================================================= */

static u32 field_read(struct axi_hub_priv *priv, const struct csr_field *f)
{
	void __iomem *base    = f->is_cfg ? priv->cfg_base : priv->sts_base;
	unsigned int  lo_word = f->bit_lo / 32;
	unsigned int  lo_bit  = f->bit_lo % 32;
	unsigned int  width   = f->bit_hi - f->bit_lo + 1;
	u32 mask = (width == 32) ? 0xFFFFFFFFU : ((1U << width) - 1U);

	return (readl(base + lo_word * 4) >> lo_bit) & mask;
}

static void field_write(struct axi_hub_priv *priv, const struct csr_field *f,
			u32 new_val)
{
	void __iomem *base    = f->is_cfg ? priv->cfg_base : priv->sts_base;
	unsigned int  lo_word = f->bit_lo / 32;
	unsigned int  lo_bit  = f->bit_lo % 32;
	unsigned int  width   = f->bit_hi - f->bit_lo + 1;
	u32 mask = (width == 32) ? 0xFFFFFFFFU : ((1U << width) - 1U);
	u32 cur, result;

	new_val &= mask;                               /* truncar al ancho del campo */
	cur      = readl(base + lo_word * 4);          /* leer palabra completa      */
	result   = (cur & ~(mask << lo_bit))           /* borrar bits del campo      */
		 | (new_val << lo_bit);                /* insertar nuevo valor       */
	writel(result, base + lo_word * 4);
}

/* =========================================================================
 * sysfs callbacks
 * ========================================================================= */

static ssize_t csr_show(struct device *dev, struct device_attribute *attr,
			char *buf)
{
	struct csr_attr *ca = to_csr_attr(attr);

	return sysfs_emit(buf, "%u\n", field_read(ca->priv, ca->field));
}

static ssize_t csr_store(struct device *dev, struct device_attribute *attr,
			 const char *buf, size_t count)
{
	struct csr_attr *ca = to_csr_attr(attr);
	u32 val;
	int ret;

	/* Los campos STS son sólo lectura — el kernel ya bloquea por modo 0444,
	 * pero lo verificamos explícitamente por claridad. */
	if (!ca->field->is_cfg)
		return -EPERM;

	ret = kstrtou32(buf, 0, &val);
	if (ret)
		return ret;

	field_write(ca->priv, ca->field, val);
	return count;
}

/* =========================================================================
 * Construcción dinámica de grupos sysfs
 *
 * Se recorre csr_fields[] y se agrupan los campos por nombre de grupo.
 * Por cada grupo único se crea un struct attribute_group con .name,
 * lo que hace que sysfs genere un subdirectorio.
 *
 * Toda la memoria se aloca con devm_* — se libera sola al hacer rmmod.
 * ========================================================================= */

static int count_fields_in_group(const char *group)
{
	int i, n = 0;

	for (i = 0; i < CSR_NFIELDS; i++)
		if (strcmp(csr_fields[i].group, group) == 0)
			n++;
	return n;
}

static int build_sysfs_groups(struct axi_hub_priv *priv)
{
	int i, g, ngroups;
	const char *seen[CSR_NFIELDS];   /* nombres de grupos únicos ya vistos */
	struct attribute_group **groups;

	/* --- 1. Recolectar nombres de grupo únicos ------------------------- */
	ngroups = 0;
	for (i = 0; i < CSR_NFIELDS; i++) {
		bool found = false;

		for (g = 0; g < ngroups; g++)
			if (strcmp(csr_fields[i].group, seen[g]) == 0) {
				found = true;
				break;
			}
		if (!found)
			seen[ngroups++] = csr_fields[i].group;
	}
	priv->ngroups = ngroups;

	/* --- 2. Array de punteros a grupos (NULL-terminado para sysfs) ----- */
	groups = devm_kcalloc(priv->dev, ngroups + 1,
			      sizeof(*groups), GFP_KERNEL);
	if (!groups)
		return -ENOMEM;

	/* --- 3. Array de csr_attr (uno por campo) -------------------------- */
	priv->csr_attrs = devm_kcalloc(priv->dev, CSR_NFIELDS,
				       sizeof(*priv->csr_attrs), GFP_KERNEL);
	if (!priv->csr_attrs)
		return -ENOMEM;

	/* --- 4. Construir un attribute_group por cada grupo único ---------- */
	for (g = 0; g < ngroups; g++) {
		struct attribute_group *grp;
		struct attribute      **attrs;
		int n    = count_fields_in_group(seen[g]);
		int slot = 0;

		grp = devm_kzalloc(priv->dev, sizeof(*grp), GFP_KERNEL);
		if (!grp)
			return -ENOMEM;

		/* n campos + centinela NULL */
		attrs = devm_kcalloc(priv->dev, n + 1,
				     sizeof(*attrs), GFP_KERNEL);
		if (!attrs)
			return -ENOMEM;

		grp->name  = seen[g];   /* apunta al string literal en csr_fields */
		grp->attrs = attrs;
		groups[g]  = grp;

		/* Recorrer la tabla y meter en este grupo sólo sus campos */
		for (i = 0; i < CSR_NFIELDS; i++) {
			struct csr_attr *ca;

			if (strcmp(csr_fields[i].group, seen[g]) != 0)
				continue;

			ca           = &priv->csr_attrs[i];
			ca->field    = &csr_fields[i];
			ca->priv     = priv;

			sysfs_attr_init(&ca->dev_attr.attr);
			ca->dev_attr.attr.name = csr_fields[i].name;
			ca->dev_attr.attr.mode = csr_fields[i].is_cfg ? 0644 : 0444;
			ca->dev_attr.show      = csr_show;
			ca->dev_attr.store     = csr_fields[i].is_cfg ? csr_store : NULL;

			attrs[slot++] = &ca->dev_attr.attr;
		}
		/* attrs[n] ya es NULL por kcalloc */
	}
	/* groups[ngroups] ya es NULL por kcalloc */

	priv->sysfs_groups = groups;
	return 0;
}

/* =========================================================================
 * probe / remove
 * ========================================================================= */

static int axi_hub_probe(struct platform_device *pdev)
{
	struct axi_hub_priv *priv;
	struct resource *res;
	int ret, i;

	/* --- Verificar que ningún campo cruce un boundary de 32 bits ------- */
	for (i = 0; i < CSR_NFIELDS; i++) {
		const struct csr_field *f = &csr_fields[i];

		if (f->bit_lo / 32 != f->bit_hi / 32) {
			dev_err(&pdev->dev,
				"campo '%s/%s' bits [%u:%u] cruza boundary de palabra — no soportado\n",
				f->group, f->name, f->bit_hi, f->bit_lo);
			return -EINVAL;
		}
	}

	priv = devm_kzalloc(&pdev->dev, sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;
	priv->dev = &pdev->dev;

	/* --- Mapear región CFG (resource 0) -------------------------------- */
	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	priv->cfg_base = devm_ioremap_resource(&pdev->dev, res);
	if (IS_ERR(priv->cfg_base)) {
		dev_err(&pdev->dev, "no se pudo mapear CFG region\n");
		return PTR_ERR(priv->cfg_base);
	}

	/* --- Mapear región STS (resource 1) -------------------------------- */
	res = platform_get_resource(pdev, IORESOURCE_MEM, 1);
	priv->sts_base = devm_ioremap_resource(&pdev->dev, res);
	if (IS_ERR(priv->sts_base)) {
		dev_err(&pdev->dev, "no se pudo mapear STS region\n");
		return PTR_ERR(priv->sts_base);
	}

	/* --- Construir y registrar grupos sysfs ---------------------------- */
	ret = build_sysfs_groups(priv);
	if (ret)
		return ret;

	ret = sysfs_create_groups(&pdev->dev.kobj,
			(const struct attribute_group **)priv->sysfs_groups);
	if (ret) {
		dev_err(&pdev->dev, "sysfs_create_groups falló: %d\n", ret);
		return ret;
	}

	platform_set_drvdata(pdev, priv);

	dev_info(&pdev->dev, "axi_hub listo: %d campos en %d grupos\n",
		 CSR_NFIELDS, priv->ngroups);
	return 0;
}

static int axi_hub_remove(struct platform_device *pdev)
{
	struct axi_hub_priv *priv = platform_get_drvdata(pdev);

	sysfs_remove_groups(&pdev->dev.kobj,
			(const struct attribute_group **)priv->sysfs_groups);
	/* devm libera automáticamente iomaps y kmallocs */
	return 0;
}

/* =========================================================================
 * Tabla OF y registro del driver
 * ========================================================================= */

static const struct of_device_id axi_hub_of_match[] = {
	{ .compatible = "xlnx,axi-hub-1.0" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, axi_hub_of_match);

static struct platform_driver axi_hub_driver = {
	.probe  = axi_hub_probe,
	.remove = axi_hub_remove,
	.driver = {
		.name           = "axi_hub",
		.of_match_table = axi_hub_of_match,
	},
};
module_platform_driver(axi_hub_driver);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("axi_hub CSR sysfs interface para Zynq-7000");
