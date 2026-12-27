// BG-SPI-V1 1.0.04. A command ACK carries no state. Accept only valid DP1 feedback via ZCL.
const cluster = 'genOnOff';
export default {
    zigbeeModel: ['BG-SPI-V1'],
    model: 'BG-SPI-V1',
    vendor: 'bagaMann',
    description: 'Gledopto GL-SPI-206P On/Off with AT32 feedback',
    ota: true,
    exposes: [{type: 'light', features: [
        {type: 'binary', name: 'state', property: 'state', access: 7, value_on: 'ON', value_off: 'OFF', value_toggle: 'TOGGLE'},
    ]}],
    fromZigbee: [{
        cluster, type: ['attributeReport', 'readResponse'],
        convert: (_model, msg) => {
            const v = msg.data.onOff;
            if (v === 1 || v === true) return {state: 'ON'};
            if (v === 0 || v === false) return {state: 'OFF'};
        },
    }],
    toZigbee: [{
        key: ['state'],
        convertSet: async (entity, key, value) => {
            const cmd = String(value).toLowerCase();
            if (!['off','on','toggle'].includes(cmd)) throw new Error('Expected OFF, ON or TOGGLE');
            await entity.command(cluster, cmd, {}, {disableDefaultResponse: false});
        },
        convertGet: async (entity) => { await entity.read(cluster, ['onOff']); },
    }],
    configure: async (device, coordinatorEndpoint) => {
        const ep = device.getEndpoint(1);
        await ep.bind(cluster, coordinatorEndpoint);
        await ep.configureReporting(cluster, [{attribute:'onOff', minimumReportInterval:0, maximumReportInterval:300, reportableChange:1}]);
        await ep.read(cluster, ['onOff']);
    },
};
