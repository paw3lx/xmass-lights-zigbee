// Zigbee2MQTT external converter for the battery powered Christmas lights (XIAO nRF52840)
// Copy to: <Z2M data directory>/external_converters/xmas_lights.mjs
import * as m from 'zigbee-herdsman-converters/lib/modernExtend';

export default {
    zigbeeModel: ['XmasLights'],
    model: 'XmasLights',
    vendor: 'DIY',
    description: 'Battery powered Christmas lights (XIAO nRF52840, Zigbee)',
    extend: [m.onOff({powerOnBehavior: false})],
    ota: true,
};
