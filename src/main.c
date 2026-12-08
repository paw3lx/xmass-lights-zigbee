/*
 * Battery powered Christmas lights - Zigbee Sleepy End Device with OTA.
 * Board: Seeed XIAO nRF52840 Sense, nRF Connect SDK + Zigbee R23 add-on.
 *
 * The On/Off cluster (server) drives pin D3 (P0.29) -> BC547B -> lights.
 * Firmware updates are delivered over Zigbee OTA (Zigbee2MQTT).
 */

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/dfu/mcuboot.h>
#include <ram_pwrdn.h>

#include <zboss_api.h>
#include <zboss_api_addons.h>
#include <zboss_api_zcl.h>
#include <zigbee/zigbee_app_utils.h>
#include <zigbee/zigbee_error_handler.h>
#include <zigbee/zigbee_fota.h>
#include <zb_nrf_platform.h>

#if !defined ZB_ED_ROLE
#error End Device role is required (CONFIG_ZIGBEE_ROLE_END_DEVICE=y).
#endif

/* Endpoint with the On/Off cluster. Must differ from CONFIG_ZIGBEE_FOTA_ENDPOINT. */
#define XMAS_ENDPOINT              1

/* Device identification used by Zigbee2MQTT. */
#define XMAS_MANUF_NAME            "DIY"
#define XMAS_MODEL_ID              "XmasLights"
#define XMAS_DATE_CODE             "20261208"

#if XMAS_ENDPOINT == CONFIG_ZIGBEE_FOTA_ENDPOINT
#error "The lights endpoint and the OTA endpoint must be different."
#endif

/* ---------- Hardware ---------- */

static const struct gpio_dt_spec lights = GPIO_DT_SPEC_GET(DT_ALIAS(lights), gpios);
static const struct gpio_dt_spec reset_btn = GPIO_DT_SPEC_GET(DT_ALIAS(reset_btn), gpios);
static const struct gpio_dt_spec led_green = GPIO_DT_SPEC_GET(DT_ALIAS(led1), gpios);
static const struct gpio_dt_spec led_red = GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios);

/* ---------- Cluster attributes ---------- */

struct xmas_ctx {
	zb_zcl_basic_attrs_ext_t basic_attr;
	zb_zcl_identify_attrs_t identify_attr;
	zb_zcl_groups_attrs_t groups_attr;
	zb_zcl_scenes_attrs_t scenes_attr;
	zb_zcl_on_off_attrs_t on_off_attr;
};

static struct xmas_ctx dev_ctx;

ZB_ZCL_DECLARE_BASIC_ATTRIB_LIST_EXT(
	basic_attr_list, &dev_ctx.basic_attr.zcl_version,
	&dev_ctx.basic_attr.app_version, &dev_ctx.basic_attr.stack_version,
	&dev_ctx.basic_attr.hw_version, dev_ctx.basic_attr.mf_name,
	dev_ctx.basic_attr.model_id, dev_ctx.basic_attr.date_code,
	&dev_ctx.basic_attr.power_source, dev_ctx.basic_attr.location_id,
	&dev_ctx.basic_attr.ph_env, dev_ctx.basic_attr.sw_ver);

ZB_ZCL_DECLARE_IDENTIFY_ATTRIB_LIST(identify_attr_list,
				    &dev_ctx.identify_attr.identify_time);

ZB_ZCL_DECLARE_GROUPS_ATTRIB_LIST(groups_attr_list,
				  &dev_ctx.groups_attr.name_support);

ZB_ZCL_DECLARE_SCENES_ATTRIB_LIST(scenes_attr_list,
				  &dev_ctx.scenes_attr.scene_count,
				  &dev_ctx.scenes_attr.current_scene,
				  &dev_ctx.scenes_attr.current_group,
				  &dev_ctx.scenes_attr.scene_valid,
				  &dev_ctx.scenes_attr.name_support);

ZB_ZCL_DECLARE_ON_OFF_ATTRIB_LIST(on_off_attr_list,
				  &dev_ctx.on_off_attr.on_off);

/* Standard HA "On/Off Output" device (0x0002). */
ZB_HA_DECLARE_ON_OFF_OUTPUT_CLUSTER_LIST(xmas_clusters,
					 on_off_attr_list,
					 basic_attr_list,
					 identify_attr_list,
					 groups_attr_list,
					 scenes_attr_list);

ZB_HA_DECLARE_ON_OFF_OUTPUT_EP(xmas_ep, XMAS_ENDPOINT, xmas_clusters);

/* The OTA endpoint is provided by the Zigbee FOTA library. */
extern zb_af_endpoint_desc_t zigbee_fota_client_ep;
ZBOSS_DECLARE_DEVICE_CTX_2_EP(xmas_device_ctx, zigbee_fota_client_ep, xmas_ep);

/* ---------- On-board LEDs (short blinks only) ---------- */

static void blink(const struct gpio_dt_spec *led, int times)
{
	for (int i = 0; i < times; i++) {
		gpio_pin_set_dt(led, 1);
		k_msleep(60);
		gpio_pin_set_dt(led, 0);
		k_msleep(200);
	}
}

static void blink_joined_work_fn(struct k_work *work)
{
	ARG_UNUSED(work);
	blink(&led_green, 3);
}

static void blink_failed_work_fn(struct k_work *work)
{
	ARG_UNUSED(work);
	blink(&led_red, 2);
}

static K_WORK_DEFINE(blink_joined_work, blink_joined_work_fn);
static K_WORK_DEFINE(blink_failed_work, blink_failed_work_fn);

/* ---------- Lights ---------- */

static void lights_set(zb_bool_t on)
{
	gpio_pin_set_dt(&lights, on ? 1 : 0);
}

static void clusters_attr_init(void)
{
	dev_ctx.basic_attr.zcl_version = ZB_ZCL_VERSION;
	dev_ctx.basic_attr.app_version = 1;
	dev_ctx.basic_attr.stack_version = 1;
	dev_ctx.basic_attr.hw_version = CONFIG_ZIGBEE_FOTA_HW_VERSION;
	dev_ctx.basic_attr.power_source = ZB_ZCL_BASIC_POWER_SOURCE_BATTERY;

	ZB_ZCL_SET_STRING_VAL(dev_ctx.basic_attr.mf_name, XMAS_MANUF_NAME,
			      ZB_ZCL_STRING_CONST_SIZE(XMAS_MANUF_NAME));
	ZB_ZCL_SET_STRING_VAL(dev_ctx.basic_attr.model_id, XMAS_MODEL_ID,
			      ZB_ZCL_STRING_CONST_SIZE(XMAS_MODEL_ID));
	ZB_ZCL_SET_STRING_VAL(dev_ctx.basic_attr.date_code, XMAS_DATE_CODE,
			      ZB_ZCL_STRING_CONST_SIZE(XMAS_DATE_CODE));
	ZB_ZCL_SET_STRING_VAL(dev_ctx.basic_attr.sw_ver,
			      CONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION,
			      ZB_ZCL_STRING_CONST_SIZE(CONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION));

	dev_ctx.identify_attr.identify_time = ZB_ZCL_IDENTIFY_IDENTIFY_TIME_DEFAULT_VALUE;

	/* Lights are off after inserting the batteries. */
	dev_ctx.on_off_attr.on_off = (zb_bool_t)ZB_ZCL_ON_OFF_IS_OFF;
	ZB_ZCL_SET_ATTRIBUTE(XMAS_ENDPOINT, ZB_ZCL_CLUSTER_ID_ON_OFF,
			     ZB_ZCL_CLUSTER_SERVER_ROLE, ZB_ZCL_ATTR_ON_OFF_ON_OFF_ID,
			     (zb_uint8_t *)&dev_ctx.on_off_attr.on_off, ZB_FALSE);
}

/* ---------- OTA ---------- */

static void confirm_image(void)
{
	if (!boot_is_img_confirmed()) {
		(void)boot_write_img_confirmed();
	}
}

static void ota_evt_handler(const struct zigbee_fota_evt *evt)
{
	switch (evt->id) {
	case ZIGBEE_FOTA_EVT_PROGRESS:
		/* No blinking - save the battery during the download. */
		break;

	case ZIGBEE_FOTA_EVT_FINISHED:
		/* Power up all RAM for MCUboot and reboot. */
		if (IS_ENABLED(CONFIG_RAM_POWER_DOWN_LIBRARY)) {
			power_up_unused_ram();
		}
		sys_reboot(SYS_REBOOT_COLD);
		break;

	case ZIGBEE_FOTA_EVT_ERROR:
		k_work_submit(&blink_failed_work);
		break;

	default:
		break;
	}
}

/* ---------- ZCL commands ---------- */

static void zcl_device_cb(zb_cb_param_t param)
{
	zb_bufid_t bufid = (zb_bufid_t)param;
	zb_zcl_device_callback_param_t *cb_param =
		ZB_BUF_GET_PARAM(bufid, zb_zcl_device_callback_param_t);

	cb_param->status = RET_OK;

	switch (cb_param->device_cb_id) {
	case ZB_ZCL_OTA_UPGRADE_VALUE_CB_ID:
		zigbee_fota_zcl_cb(bufid);
		break;

	case ZB_ZCL_SET_ATTR_VALUE_CB_ID:
		if (cb_param->cb_param.set_attr_value_param.cluster_id == ZB_ZCL_CLUSTER_ID_ON_OFF &&
		    cb_param->cb_param.set_attr_value_param.attr_id == ZB_ZCL_ATTR_ON_OFF_ON_OFF_ID) {
			lights_set((zb_bool_t)cb_param->cb_param.set_attr_value_param.values.data8);
		} else {
			cb_param->status = RET_NOT_IMPLEMENTED;
		}
		break;

	default:
		cb_param->status = RET_NOT_IMPLEMENTED;
		break;
	}
}

/* ---------- Zigbee stack signals ---------- */

void zboss_signal_handler(zb_cb_param_t param)
{
	zb_zdo_app_signal_hdr_t *sig_hdr = NULL;
	zb_zdo_app_signal_type_t sig = zb_get_app_signal(param, &sig_hdr);
	zb_ret_t status = ZB_GET_APP_SIGNAL_STATUS(param);

	/* The OTA library needs to see every signal. */
	zigbee_fota_signal_handler(param);

	switch (sig) {
	case ZB_BDB_SIGNAL_DEVICE_FIRST_START:
	case ZB_BDB_SIGNAL_DEVICE_REBOOT:
	case ZB_BDB_SIGNAL_STEERING:
		ZB_ERROR_CHECK(zigbee_default_signal_handler(param));
		if (status == RET_OK && ZB_JOINED()) {
			/* How often to poll the parent for commands (reaction delay). */
			zb_zdo_pim_set_long_poll_interval(CONFIG_XMAS_POLL_INTERVAL_MS);
			k_work_submit(&blink_joined_work);
		} else if (status != RET_OK) {
			k_work_submit(&blink_failed_work);
		}
		break;

	default:
		ZB_ERROR_CHECK(zigbee_default_signal_handler(param));
		break;
	}

	if (param) {
		zb_buf_free(param);
	}
}

/* ---------- Startup ---------- */

static void gpio_init(void)
{
	gpio_pin_configure_dt(&lights, GPIO_OUTPUT_INACTIVE);
	gpio_pin_configure_dt(&led_green, GPIO_OUTPUT_INACTIVE);
	gpio_pin_configure_dt(&led_red, GPIO_OUTPUT_INACTIVE);
	gpio_pin_configure_dt(&reset_btn, GPIO_INPUT);
}

int main(void)
{
	bool factory_reset;

	gpio_init();

	/* Button D1 held while inserting the batteries = erase network data. */
	k_msleep(50);
	factory_reset = gpio_pin_get_dt(&reset_btn) == 1;
	if (factory_reset) {
		blink(&led_red, 5);
	}
	/* The button uses a pull-up - disconnect it after the check to save power. */
	gpio_pin_configure_dt(&reset_btn, GPIO_DISCONNECTED);

	zigbee_erase_persistent_storage(factory_reset ? ZB_TRUE : ZB_FALSE);

	zb_set_ed_timeout(ED_AGING_TIMEOUT_64MIN);
	zb_set_keepalive_timeout(ZB_MILLISECONDS_TO_BEACON_INTERVAL(30000));

	/* Sleepy End Device mode. */
	zigbee_configure_sleepy_behavior(true);

	if (IS_ENABLED(CONFIG_RAM_POWER_DOWN_LIBRARY)) {
		power_down_unused_ram();
	}

	/* Mark the running firmware as good. */
	confirm_image();

	zigbee_fota_init(ota_evt_handler);
	ZB_ZCL_REGISTER_DEVICE_CB(zcl_device_cb);

	ZB_AF_REGISTER_DEVICE_CTX(&xmas_device_ctx);
	clusters_attr_init();

	zigbee_enable();

	while (1) {
		k_sleep(K_FOREVER);
	}

	return 0;
}
