// Zigbee2MQTT external converter for the battery powered Christmas lights (XIAO nRF52840)
// Copy to: <Z2M data directory>/external_converters/xmas_lights.mjs
import * as m from 'zigbee-herdsman-converters/lib/modernExtend';

export default {
    zigbeeModel: ['XmasLights'],
    model: 'XmasLights',
    vendor: 'DIY',
    description: 'Battery powered Christmas lights (XIAO nRF52840, Zigbee)',
    extend: [
        // Dimmable light (firmware 1.1.0+): on/off plus brightness, shown in
        // Home Assistant as one light entity with a brightness slider.
        m.light({powerOnBehavior: false, effect: false, configureReporting: true}),
        // The device measures the battery once per hour (while the lights are off).
        // Report on every 0.1 V / 1 % change, and at least every 4 hours.
        m.battery({
            percentage: true,
            voltage: true,
            voltageReporting: true,
            percentageReportingConfig: {min: '1_HOUR', max: '4_HOURS', change: 2},
            voltageReportingConfig: {min: '1_HOUR', max: '4_HOURS', change: 1},
        }),
    ],
    ota: true,
};
