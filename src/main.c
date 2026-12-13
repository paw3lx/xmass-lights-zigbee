/*
 * Battery powered Christmas lights - Zigbee Sleepy End Device with OTA.
 * Board: Seeed XIAO nRF52840 Sense, nRF Connect SDK + Zigbee R23 add-on.
 *
 * The On/Off and Level Control clusters (server) drive pin D3 (P0.29) with
 * PWM -> BC547B -> lights, so the lights can be dimmed.
 * The Power Configuration cluster reports the battery voltage and level.
 * Firmware updates are delivered over Zigbee OTA (Zigbee2MQTT).
 */

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/adc.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/pwm.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/dfu/mcuboot.h>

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

LOG_MODULE_REGISTER(app, LOG_LEVEL_INF);

#if XMAS_ENDPOINT == CONFIG_ZIGBEE_FOTA_ENDPOINT
#error "The lights endpoint and the OTA endpoint must be different."
#endif

/* ---------- Hardware ---------- */

static const struct pwm_dt_spec lights = PWM_DT_SPEC_GET(DT_ALIAS(lights));
static const struct gpio_dt_spec reset_btn = GPIO_DT_SPEC_GET(DT_ALIAS(reset_btn), gpios);
static const struct gpio_dt_spec led_green = GPIO_DT_SPEC_GET(DT_ALIAS(led1), gpios);
static const struct gpio_dt_spec led_red = GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios);

/* Internal SAADC channel measuring the supply voltage (VDD = battery voltage). */
static const struct adc_dt_spec vdd_adc = ADC_DT_SPEC_GET_BY_IDX(DT_PATH(zephyr_user), 0);

/* ---------- Cluster attributes ---------- */

struct battery_attrs {
	zb_uint8_t voltage;       /* units of 100 mV */
	zb_uint8_t size;          /* ZCL battery size enum */
	zb_uint8_t quantity;
	zb_uint8_t percentage;    /* units of 0.5 % (200 = 100 %) */
};

struct xmas_ctx {
	zb_zcl_basic_attrs_ext_t basic_attr;
	zb_zcl_identify_attrs_t identify_attr;
	zb_zcl_groups_attrs_t groups_attr;
	zb_zcl_scenes_attrs_t scenes_attr;
	zb_zcl_on_off_attrs_t on_off_attr;
	zb_zcl_level_control_attrs_t level_attr;
	struct battery_attrs battery_attr;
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

ZB_ZCL_DECLARE_LEVEL_CONTROL_ATTRIB_LIST(level_attr_list,
					 &dev_ctx.level_attr.current_level,
					 &dev_ctx.level_attr.remaining_time);

/*
 * Power Configuration (battery) attributes. Declared by hand, because the
 * ZBOSS helper macros do not mark BatteryVoltage as reportable.
 */
ZB_ZCL_START_DECLARE_ATTRIB_LIST_CLUSTER_REVISION(power_config_attr_list, ZB_ZCL_POWER_CONFIG)
	{
		ZB_ZCL_ATTR_POWER_CONFIG_BATTERY_VOLTAGE_ID,
		ZB_ZCL_ATTR_TYPE_U8,
		ZB_ZCL_ATTR_ACCESS_READ_ONLY | ZB_ZCL_ATTR_ACCESS_REPORTING,
		(ZB_ZCL_NON_MANUFACTURER_SPECIFIC),
		(void *)&dev_ctx.battery_attr.voltage
	},
	{
		ZB_ZCL_ATTR_POWER_CONFIG_BATTERY_PERCENTAGE_REMAINING_ID,
		ZB_ZCL_ATTR_TYPE_U8,
		ZB_ZCL_ATTR_ACCESS_READ_ONLY | ZB_ZCL_ATTR_ACCESS_REPORTING,
		(ZB_ZCL_NON_MANUFACTURER_SPECIFIC),
		(void *)&dev_ctx.battery_attr.percentage
	},
	{
		ZB_ZCL_ATTR_POWER_CONFIG_BATTERY_SIZE_ID,
		ZB_ZCL_ATTR_TYPE_8BIT_ENUM,
		ZB_ZCL_ATTR_ACCESS_READ_ONLY,
		(ZB_ZCL_NON_MANUFACTURER_SPECIFIC),
		(void *)&dev_ctx.battery_attr.size
	},
	{
		ZB_ZCL_ATTR_POWER_CONFIG_BATTERY_QUANTITY_ID,
		ZB_ZCL_ATTR_TYPE_U8,
		ZB_ZCL_ATTR_ACCESS_READ_ONLY,
		(ZB_ZCL_NON_MANUFACTURER_SPECIFIC),
		(void *)&dev_ctx.battery_attr.quantity
	},
ZB_ZCL_FINISH_DECLARE_ATTRIB_LIST;

/* Dimmable Light device (0x0101) clusters + Power Configuration. */
#define XMAS_IN_CLUSTER_NUM        7
#define XMAS_OUT_CLUSTER_NUM       0
#define XMAS_REPORT_ATTR_COUNT     (ZB_ZCL_ON_OFF_REPORT_ATTR_COUNT + \
				    ZB_ZCL_LEVEL_CONTROL_REPORT_ATTR_COUNT + 2)
/* Level Control needs one context for running level transitions. */
#define XMAS_LEVEL_CTRL_CTX_COUNT  1

static zb_zcl_cluster_desc_t xmas_clusters[] = {
	ZB_ZCL_CLUSTER_DESC(ZB_ZCL_CLUSTER_ID_IDENTIFY,
			    ZB_ZCL_ARRAY_SIZE(identify_attr_list, zb_zcl_attr_t),
			    identify_attr_list, ZB_ZCL_CLUSTER_SERVER_ROLE,
			    ZB_ZCL_MANUF_CODE_INVALID),
	ZB_ZCL_CLUSTER_DESC(ZB_ZCL_CLUSTER_ID_BASIC,
			    ZB_ZCL_ARRAY_SIZE(basic_attr_list, zb_zcl_attr_t),
			    basic_attr_list, ZB_ZCL_CLUSTER_SERVER_ROLE,
			    ZB_ZCL_MANUF_CODE_INVALID),
	ZB_ZCL_CLUSTER_DESC(ZB_ZCL_CLUSTER_ID_ON_OFF,
			    ZB_ZCL_ARRAY_SIZE(on_off_attr_list, zb_zcl_attr_t),
			    on_off_attr_list, ZB_ZCL_CLUSTER_SERVER_ROLE,
			    ZB_ZCL_MANUF_CODE_INVALID),
	ZB_ZCL_CLUSTER_DESC(ZB_ZCL_CLUSTER_ID_LEVEL_CONTROL,
			    ZB_ZCL_ARRAY_SIZE(level_attr_list, zb_zcl_attr_t),
			    level_attr_list, ZB_ZCL_CLUSTER_SERVER_ROLE,
			    ZB_ZCL_MANUF_CODE_INVALID),
	ZB_ZCL_CLUSTER_DESC(ZB_ZCL_CLUSTER_ID_GROUPS,
			    ZB_ZCL_ARRAY_SIZE(groups_attr_list, zb_zcl_attr_t),
			    groups_attr_list, ZB_ZCL_CLUSTER_SERVER_ROLE,
			    ZB_ZCL_MANUF_CODE_INVALID),
	ZB_ZCL_CLUSTER_DESC(ZB_ZCL_CLUSTER_ID_SCENES,
			    ZB_ZCL_ARRAY_SIZE(scenes_attr_list, zb_zcl_attr_t),
			    scenes_attr_list, ZB_ZCL_CLUSTER_SERVER_ROLE,
			    ZB_ZCL_MANUF_CODE_INVALID),
	ZB_ZCL_CLUSTER_DESC(ZB_ZCL_CLUSTER_ID_POWER_CONFIG,
			    ZB_ZCL_ARRAY_SIZE(power_config_attr_list, zb_zcl_attr_t),
			    power_config_attr_list, ZB_ZCL_CLUSTER_SERVER_ROLE,
			    ZB_ZCL_MANUF_CODE_INVALID),
};

/* Extra macro level so XMAS_*_CLUSTER_NUM expand before ZBOSS pastes them with ##. */
#define XMAS_DECLARE_SIMPLE_DESC(in_num, out_num) ZB_DECLARE_SIMPLE_DESC(in_num, out_num)
XMAS_DECLARE_SIMPLE_DESC(XMAS_IN_CLUSTER_NUM, XMAS_OUT_CLUSTER_NUM);
ZB_AF_SIMPLE_DESC_TYPE(XMAS_IN_CLUSTER_NUM, XMAS_OUT_CLUSTER_NUM) simple_desc_xmas_ep = {
	XMAS_ENDPOINT,
	ZB_AF_HA_PROFILE_ID,
	ZB_HA_DIMMABLE_LIGHT_DEVICE_ID,
	ZB_HA_DEVICE_VER_DIMMABLE_LIGHT,
	0,
	XMAS_IN_CLUSTER_NUM,
	XMAS_OUT_CLUSTER_NUM,
	{
		ZB_ZCL_CLUSTER_ID_BASIC,
		ZB_ZCL_CLUSTER_ID_IDENTIFY,
		ZB_ZCL_CLUSTER_ID_ON_OFF,
		ZB_ZCL_CLUSTER_ID_LEVEL_CONTROL,
		ZB_ZCL_CLUSTER_ID_SCENES,
		ZB_ZCL_CLUSTER_ID_GROUPS,
		ZB_ZCL_CLUSTER_ID_POWER_CONFIG,
	}
};

ZBOSS_DEVICE_DECLARE_REPORTING_CTX(reporting_info_xmas_ep, XMAS_REPORT_ATTR_COUNT);
ZBOSS_DEVICE_DECLARE_LEVEL_CONTROL_CTX(level_ctrl_ctx_xmas_ep, XMAS_LEVEL_CTRL_CTX_COUNT);

ZB_AF_DECLARE_ENDPOINT_DESC(xmas_ep, XMAS_ENDPOINT, ZB_AF_HA_PROFILE_ID, 0, NULL,
			    ZB_ZCL_ARRAY_SIZE(xmas_clusters, zb_zcl_cluster_desc_t),
			    xmas_clusters,
			    (zb_af_simple_desc_1_1_t *)&simple_desc_xmas_ep,
			    XMAS_REPORT_ATTR_COUNT, reporting_info_xmas_ep,
			    XMAS_LEVEL_CTRL_CTX_COUNT, level_ctrl_ctx_xmas_ep);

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

/* True while the lights draw current (any brightness above zero). */
static bool lights_on;

/* Brightness to use when switched on while CurrentLevel is 0. */
static zb_uint8_t last_on_level = ZB_ZCL_LEVEL_CONTROL_LEVEL_MAX_VALUE;

/*
 * Drive the lights with a brightness of 0..255.
 *
 * LEDs look much brighter than their duty cycle at low levels, so a simple
 * gamma curve (duty = level^2) makes the Home Assistant slider feel even.
 * At 0 % and 100 % the PWM driver stops the PWM peripheral and drives the
 * pin as a plain GPIO, so standby current is unchanged.
 */
static void lights_output(zb_uint8_t level)
{
	uint32_t period = lights.period;
	uint32_t pulse;

	lights_on = (level > 0U);

	if (!IS_ENABLED(CONFIG_XMAS_DIMMING) || level == 0U ||
	    level == ZB_ZCL_LEVEL_CONTROL_LEVEL_MAX_VALUE) {
		pulse = lights_on ? period : 0U;
	} else {
		pulse = (uint32_t)(((uint64_t)period * level * level) / (255U * 255U));
		/* Keep the lowest levels visible: at least 0.1 % duty. */
		pulse = MAX(pulse, period / 1000U);
	}

	(void)pwm_set_pulse_dt(&lights, pulse);
}

/* Apply the current On/Off and Level Control state to the output. */
static void lights_update(zb_bool_t on, zb_uint8_t level)
{
	if (!on) {
		lights_output(0U);
		return;
	}

	if (level == 0U) {
		level = last_on_level;
	}
	lights_output(level);
}

static void on_off_set(zb_bool_t on)
{
	dev_ctx.on_off_attr.on_off = on;
	lights_update(on, dev_ctx.level_attr.current_level);
}

/* Called for Move to Level and for every step of a level transition. */
static void level_set(zb_uint8_t level)
{
	if (level > 0U) {
		last_on_level = level;
	}

	dev_ctx.level_attr.current_level = level;
	ZB_ZCL_SET_ATTRIBUTE(XMAS_ENDPOINT, ZB_ZCL_CLUSTER_ID_LEVEL_CONTROL,
			     ZB_ZCL_CLUSTER_SERVER_ROLE,
			     ZB_ZCL_ATTR_LEVEL_CONTROL_CURRENT_LEVEL_ID,
			     &dev_ctx.level_attr.current_level, ZB_FALSE);

	/* A level change does not switch the lights on by itself. */
	lights_update((zb_bool_t)dev_ctx.on_off_attr.on_off, level);
}

/* ---------- Network rejoin retry ---------- */

#define REJOIN_RETRY_INTERVAL_MS  (CONFIG_XMAS_REJOIN_RETRY_INTERVAL_MIN * 60U * 1000U)

/*
 * The Zigbee app utils give up joining/rejoining after
 * CONFIG_ZIGBEE_DEV_REJOIN_TIMEOUT_MS and then wait for user input (normally a
 * button press). Act as that user input periodically, so the device keeps
 * trying on its own. user_input_indicate() does nothing while a rejoin round
 * is still running or the device is on a network.
 */
static void rejoin_retry_cb(zb_cb_param_t param)
{
	ARG_UNUSED(param);

	if (!ZB_JOINED()) {
		user_input_indicate();
	}

	ZB_SCHEDULE_APP_ALARM(rejoin_retry_cb, 0,
			      ZB_MILLISECONDS_TO_BEACON_INTERVAL(REJOIN_RETRY_INTERVAL_MS));
}

/* ---------- Battery ---------- */

#define BATTERY_MEASURE_INTERVAL_MS   (CONFIG_XMAS_BATTERY_MEASURE_INTERVAL_MIN * 60U * 1000U)
#define BATTERY_RETRY_INTERVAL_MS     (10U * 60U * 1000U)
#define BATTERY_FIRST_MEASURE_MS      (5U * 1000U)

/*
 * 2x AA alkaline discharge curve (pack voltage in mV -> % remaining),
 * measured with no load. Linear interpolation between the points.
 */
static const struct {
	uint16_t mv;
	uint8_t percent;
} battery_curve[] = {
	{ 3000, 100 },
	{ 2900,  90 },
	{ 2800,  75 },
	{ 2700,  60 },
	{ 2600,  45 },
	{ 2500,  30 },
	{ 2400,  20 },
	{ 2200,  10 },
	{ 2000,   0 },
};

static uint8_t battery_percent(int32_t mv)
{
	if (mv >= battery_curve[0].mv) {
		return battery_curve[0].percent;
	}

	for (size_t i = 1; i < ARRAY_SIZE(battery_curve); i++) {
		if (mv >= battery_curve[i].mv) {
			int32_t mv_hi = battery_curve[i - 1].mv;
			int32_t mv_lo = battery_curve[i].mv;
			int32_t p_hi = battery_curve[i - 1].percent;
			int32_t p_lo = battery_curve[i].percent;

			return (uint8_t)(p_lo + (mv - mv_lo) * (p_hi - p_lo) / (mv_hi - mv_lo));
		}
	}

	return 0;
}

static bool adc_ready;

static int adc_init(void)
{
	int err;

	if (!adc_is_ready_dt(&vdd_adc)) {
		return -ENODEV;
	}

	err = adc_channel_setup_dt(&vdd_adc);
	adc_ready = (err == 0);
	return err;
}

static int battery_read_mv(int32_t *mv)
{
	int16_t sample;
	int32_t sum = 0;
	struct adc_sequence sequence = {
		.buffer = &sample,
		.buffer_size = sizeof(sample),
	};
	int err;

	/* Retry the channel setup if it failed at startup. */
	if (!adc_ready) {
		err = adc_init();
		if (err) {
			return err;
		}
	}

	adc_sequence_init_dt(&vdd_adc, &sequence);

	/* Average a few samples to reduce noise. */
	for (int i = 0; i < 4; i++) {
		err = adc_read_dt(&vdd_adc, &sequence);
		if (err) {
			return err;
		}
		sum += MAX(sample, 0);
	}

	*mv = sum / 4;
	return adc_raw_to_millivolts_dt(&vdd_adc, mv);
}

/* Runs in the ZBOSS thread (scheduled with ZB_SCHEDULE_APP_ALARM). */
static void battery_measure_cb(zb_cb_param_t param)
{
	int32_t mv;

	ARG_UNUSED(param);

	/* The lights load the batteries and pull the voltage down - measure only when off. */
	if (lights_on) {
		ZB_SCHEDULE_APP_ALARM(battery_measure_cb, 0,
				      ZB_MILLISECONDS_TO_BEACON_INTERVAL(BATTERY_RETRY_INTERVAL_MS));
		return;
	}

	if (battery_read_mv(&mv) == 0) {
		dev_ctx.battery_attr.voltage = (zb_uint8_t)CLAMP((mv + 50) / 100, 0, 255);
		dev_ctx.battery_attr.percentage = battery_percent(mv) * 2;

		ZB_ZCL_SET_ATTRIBUTE(XMAS_ENDPOINT, ZB_ZCL_CLUSTER_ID_POWER_CONFIG,
				     ZB_ZCL_CLUSTER_SERVER_ROLE,
				     ZB_ZCL_ATTR_POWER_CONFIG_BATTERY_VOLTAGE_ID,
				     &dev_ctx.battery_attr.voltage, ZB_FALSE);
		ZB_ZCL_SET_ATTRIBUTE(XMAS_ENDPOINT, ZB_ZCL_CLUSTER_ID_POWER_CONFIG,
				     ZB_ZCL_CLUSTER_SERVER_ROLE,
				     ZB_ZCL_ATTR_POWER_CONFIG_BATTERY_PERCENTAGE_REMAINING_ID,
				     &dev_ctx.battery_attr.percentage, ZB_FALSE);
	}

	ZB_SCHEDULE_APP_ALARM(battery_measure_cb, 0,
			      ZB_MILLISECONDS_TO_BEACON_INTERVAL(BATTERY_MEASURE_INTERVAL_MS));
}

static void battery_start_measurements(void)
{
	/* Restart the cycle so repeated join signals do not stack up alarms. */
	(void)ZB_SCHEDULE_APP_ALARM_CANCEL(battery_measure_cb, ZB_ALARM_ANY_PARAM);
	ZB_SCHEDULE_APP_ALARM(battery_measure_cb, 0,
			      ZB_MILLISECONDS_TO_BEACON_INTERVAL(BATTERY_FIRST_MEASURE_MS));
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

	dev_ctx.battery_attr.size = ZB_ZCL_POWER_CONFIG_BATTERY_SIZE_AA;
	dev_ctx.battery_attr.quantity = 2;
	dev_ctx.battery_attr.voltage = 0;
	dev_ctx.battery_attr.percentage = 0xFF; /* unknown until the first measurement */

	/* Lights are off after inserting the batteries, at full brightness when switched on. */
	dev_ctx.on_off_attr.on_off = (zb_bool_t)ZB_ZCL_ON_OFF_IS_OFF;
	ZB_ZCL_SET_ATTRIBUTE(XMAS_ENDPOINT, ZB_ZCL_CLUSTER_ID_ON_OFF,
			     ZB_ZCL_CLUSTER_SERVER_ROLE, ZB_ZCL_ATTR_ON_OFF_ON_OFF_ID,
			     (zb_uint8_t *)&dev_ctx.on_off_attr.on_off, ZB_FALSE);

	dev_ctx.level_attr.current_level = ZB_ZCL_LEVEL_CONTROL_LEVEL_MAX_VALUE;
	dev_ctx.level_attr.remaining_time = ZB_ZCL_LEVEL_CONTROL_REMAINING_TIME_DEFAULT_VALUE;
	ZB_ZCL_SET_ATTRIBUTE(XMAS_ENDPOINT, ZB_ZCL_CLUSTER_ID_LEVEL_CONTROL,
			     ZB_ZCL_CLUSTER_SERVER_ROLE,
			     ZB_ZCL_ATTR_LEVEL_CONTROL_CURRENT_LEVEL_ID,
			     &dev_ctx.level_attr.current_level, ZB_FALSE);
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

	case ZB_ZCL_LEVEL_CONTROL_SET_VALUE_CB_ID:
		level_set(cb_param->cb_param.level_control_set_value_param.new_value);
		break;

	case ZB_ZCL_SET_ATTR_VALUE_CB_ID: {
		zb_uint16_t cluster_id = cb_param->cb_param.set_attr_value_param.cluster_id;
		zb_uint16_t attr_id = cb_param->cb_param.set_attr_value_param.attr_id;

		if (cluster_id == ZB_ZCL_CLUSTER_ID_ON_OFF &&
		    attr_id == ZB_ZCL_ATTR_ON_OFF_ON_OFF_ID) {
			on_off_set((zb_bool_t)cb_param->cb_param.set_attr_value_param.values.data8);
		} else if (cluster_id == ZB_ZCL_CLUSTER_ID_LEVEL_CONTROL &&
			   attr_id == ZB_ZCL_ATTR_LEVEL_CONTROL_CURRENT_LEVEL_ID) {
			level_set((zb_uint8_t)cb_param->cb_param.set_attr_value_param.values.data16);
		} else {
			cb_param->status = RET_NOT_IMPLEMENTED;
		}
		break;
	}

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
	/* A rejoin that succeeds after a failed first attempt ends here. */
	case ZB_BDB_SIGNAL_TC_REJOIN_DONE:
		ZB_ERROR_CHECK(zigbee_default_signal_handler(param));
		if (status == RET_OK && ZB_JOINED()) {
			/* How often to poll the parent for commands (reaction delay). */
			zb_zdo_pim_set_long_poll_interval(CONFIG_XMAS_POLL_INTERVAL_MS);
			battery_start_measurements();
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
	gpio_pin_configure_dt(&led_green, GPIO_OUTPUT_INACTIVE);
	gpio_pin_configure_dt(&led_red, GPIO_OUTPUT_INACTIVE);
	gpio_pin_configure_dt(&reset_btn, GPIO_INPUT);
}

static void lights_init(void)
{
	/* The 47 kOhm pull-down keeps the lights off if the PWM is not ready. */
	if (pwm_is_ready_dt(&lights)) {
		lights_output(0U);
	}
}

int main(void)
{
	bool factory_reset;

	gpio_init();
	lights_init();
	(void)adc_init();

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

	/*
	 * Unused RAM is intentionally NOT powered down (ram_pwrdn library).
	 * The RAM power switches survive soft resets, so MCUboot would crash
	 * on its stack at the top of RAM after any reboot other than a battery
	 * pull. Keeping all RAM on costs only ~1.6 uA.
	 */

	/* Mark the running firmware as good. */
	confirm_image();

	zigbee_fota_init(ota_evt_handler);
	ZB_ZCL_REGISTER_DEVICE_CB(zcl_device_cb);

	ZB_AF_REGISTER_DEVICE_CTX(&xmas_device_ctx);
	clusters_attr_init();

	zigbee_enable();

	/*
	 * Start the battery measurement cycle right away, independent of the
	 * network state. Each successful (re)join restarts it to send a fresh
	 * value soon after joining.
	 */
	battery_start_measurements();

	/* Keep trying to join if the stack gives up and waits for user input. */
	ZB_SCHEDULE_APP_ALARM(rejoin_retry_cb, 0,
			      ZB_MILLISECONDS_TO_BEACON_INTERVAL(REJOIN_RETRY_INTERVAL_MS));

	while (1) {
		k_sleep(K_FOREVER);
	}

	return 0;
}
