// Zigbee2MQTT external converter for the battery powered Christmas lights (XIAO nRF52840)
// Copy to: <Z2M data directory>/external_converters/xmas_lights.mjs
import {Zcl} from 'zigbee-herdsman';
import * as m from 'zigbee-herdsman-converters/lib/modernExtend';

export default {
    zigbeeModel: ['XmasLights'],
    model: 'XmasLights',
    vendor: 'DIY',
    description: 'Battery powered Christmas lights (XIAO nRF52840, Zigbee)',
    extend: [
        // Custom cluster of the firmware (1.2.0+) that selects the light effect.
        m.deviceAddCustomCluster('xmasEffects', {
            name: 'xmasEffects',
            ID: 0xfc00,
            attributes: {
                effect: {name: 'effect', ID: 0x0000, type: Zcl.DataType.ENUM8, write: true},
            },
            commands: {},
            commandsResponse: {},
        }),
        // Dimmable light (firmware 1.1.0+): on/off plus brightness, shown in
        // Home Assistant as one light entity with a brightness slider.
        // The built-in identify effects stay off; the effects come from below.
        m.light({powerOnBehavior: false, effect: false, configureReporting: true}),
        // Light effect (firmware 1.2.0+). An enum named "effect" becomes the
        // effect list of the Home Assistant light entity. The effect runs on
        // the device; the brightness setting is its peak.
        m.enumLookup({
            name: 'effect',
            cluster: 'xmasEffects',
            attribute: 'effect',
            description: 'Light effect, running on the device. Resets to Solid after a battery change.',
            // Shown as-is in the Home Assistant effect list (MQTT entities
            // cannot have per-option icons, so the names start with an emoji).
            // Automations must use the same strings, e.g. effect: "🕯️ Candle".
            lookup: {
                '💡 Solid': 0,
                '🌊 Breathe': 1,
                '🕯️ Candle': 2,
                '✨ Twinkle': 3,
                '🌅 Slow glow': 4,
                '⚡ Blink': 5,
            },
        }),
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
