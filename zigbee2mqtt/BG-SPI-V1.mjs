// BG-SPI-V1 1.0.10. One light. No optimistic state from a successful UART write.
const on = 'genOnOff', level = 'genLevelCtrl', color = 'lightingColorCtrl';
const type = ['attributeReport','readResponse'];
const valid = (v, min, max) => Number.isInteger(v) && v >= min && v <= max;
const number = (v, min, max) => {
    if (typeof v !== 'number' || !Number.isFinite(v) || v < min || v > max) throw new Error('Value outside supported range');
    return v;
};
const numeric = (name, value_min, value_max) => ({type:'numeric',name,property:name,access:7,value_min,value_max});
const attributes = {
    state:[on,['onOff']], brightness:[level,['currentLevel']],
    color:[color,['currentHue','currentSaturation','colorMode']], color_temp:[color,['colorTemperature','colorMode']],
};
// Gledopto GL-SPI-206P gt5al3bl. Values are wire indices, never sort.
const strip = {
    chip_type:{id:0xf102,values:['WS2801','LPD6803','LPD8803','WS2811','TM1814B','TM1934A','SK6812','SK9822','UCS8904B','WS2805'],
        description:'SPI chip. For WS2812B try the WS2811 profile (no separate MCU code).'},
    light_bead_sequence:{id:0xf101,values:['RGB','RBG','GRB','GBR','BRG','BGR','RGBW','RBGW','GRBW','GBRW','BRGW','BGRW','WRGB','WRBG','WGRB','WGBR','WBRG','WBGR'],
        description:'Channel order. Choose a three-letter order for WS2811 and WS2812B.'},
    lightpixel_number_set:{id:0xf103,description:'Addressable pixels (ICs), including grouped LEDs as one pixel per IC.'},
};
const stripIds=Object.values(strip).map(s=>s.id);
const stripExposes=Object.entries(strip).map(([name,s])=>({
    ...(s.values ? {name,property:name,access:7,type:'enum',values:s.values} :
        {...numeric(name,10,1000),value_step:1,unit:'px'}),description:s.description,
}));
const stripConverters=Object.entries(strip).map(([name,s])=>({
    key:[name],
    convertGet:async entity=>{await entity.read(color,[s.id]);},
    convertSet:async (entity,key,input)=>{
        if (typeof entity.read!=='function' || entity.members) throw new Error('Configure one strip at a time');
        const value=s.values ? s.values.indexOf(input) : input;
        if (!(s.values ? valid(value,0,s.values.length-1) : valid(value,10,1000))) throw new Error('Invalid '+name);
        await entity.write(color,{[s.id]:{value,type:s.values?0x30:0x21}});
        // A ZCL write only queues transmission. Publish only MCU-confirmed data.
        for (const ms of [320,480,1000]) {
            await new Promise(resolve=>setTimeout(resolve,ms));
            const data=await entity.read(color,[s.id]);
            if (data?.[s.id]===value) return {state:{[name]:input}};
        }
        throw new Error('No matching AT32 report for '+name+'. Check SWS [STRIP] before retrying.');
    },
}));
export default {
    zigbeeModel: ['BG-SPI-V1'],
    model: 'BG-SPI-V1',
    vendor: 'bagaMann',
    description: 'Gledopto GL-SPI-206P, shared dimmer, white and HS colour',
    ota: true,
    exposes: [{type:'light',features:[
        {type:'binary',name:'state',property:'state',access:7,value_on:'ON',value_off:'OFF',value_toggle:'TOGGLE'},
        {...numeric('brightness',0,254),value_step:1,
            presets:[0,25,50,75,100].map(n=>({name:n+'%',value:Math.round(n*254/100),description:n+'%'}))},
        {...numeric('color_temp',153,370),unit:'mired',value_step:1,
            presets:[2700,3000,4000,5000,6500].map(k=>({name:k+'K',value:Math.round(1000000/k),description:k+' K'}))},
        {type:'composite',name:'color_hs',property:'color',access:7,features:[numeric('hue',0,360),numeric('saturation',0,100)]},
    ]},...stripExposes,{...numeric('on_off_transition_time',0,5),value_step:0.1,unit:'s',
        description:'On/off fade in seconds. Zero disables it. Resets to 0.5 s on restart.'}],
    fromZigbee: [{
        cluster:on,type,
        convert: (_model,msg) => {
            const v=msg.data.onOff;
            if (v===1 || v===true) {
                const b=msg.endpoint?.getClusterAttributeValue?.(level,'currentLevel');
                return valid(b,1,254) ? {state:'ON',brightness:b} : {state:'ON'};
            }
            if (v===0 || v===false) return {state:'OFF',brightness:0};
        },
    },{
        cluster:level,type,
        convert: (_model,msg,_publish,_options,meta) => {
            const ds=msg.data.onOffTransitionTime;
            const extra=valid(ds,0,50)?{on_off_transition_time:ds/10}:{};
            const v=msg.data.currentLevel;
            if (!valid(v,1,254)) return Object.keys(extra).length?extra:undefined;
            if (meta?.state?.state==='OFF') return {...extra,brightness:0};
            return {...extra,brightness:v};
        },
    },{
        cluster:color,type,
        convert: (_model,{data},_publish,_options,meta) => {
            const result={};
            for (const [name,s] of Object.entries(strip)) {
                const v=data[s.id];
                if (s.values ? valid(v,0,s.values.length-1) : valid(v,10,1000))
                    result[name]=s.values?s.values[v]:v;
            }
            if (data.colorMode===0 || data.colorMode===2) result.color_mode=data.colorMode===0?'hs':'color_temp';
            if (valid(data.colorTemperature,153,370)) result.color_temp=data.colorTemperature;
            const prev=meta?.state?.color ?? {};
            const hue=valid(data.currentHue,0,254) ? data.currentHue*360/254 : undefined;
            const saturation=valid(data.currentSaturation,0,254) ? data.currentSaturation*100/254 : undefined;
            if (hue!==undefined || saturation!==undefined) {
                result.color={};
                if ((hue??prev.hue)!==undefined) result.color.hue=Math.round(hue??prev.hue);
                if ((saturation??prev.saturation)!==undefined) result.color.saturation=Math.round(saturation??prev.saturation);
            }
            if (Object.keys(result).length) return result;
        },
    }],
    toZigbee: [{
        key:['state','brightness','brightness_percent','color_temp','color','transition'],
        convertSet: async (entity,key,value,meta) => {
            const m=meta?.message ?? {[key]:value};
            const send=(cluster,cmd,data)=>entity.command(cluster,cmd,data,{disableDefaultResponse:false});
            const state=String(m.state??'ON').toLowerCase();
            if (!['on','off','toggle'].includes(state)) throw new Error('Expected OFF, ON or TOGGLE');
            const time=Math.round(number(m.transition??0,0,6553.4)*10);
            const b=m.brightness!==undefined ? Math.min(254,Math.round(number(m.brightness,0,255))) :
                m.brightness_percent===undefined ? undefined : Math.round(number(m.brightness_percent,0,100)*254/100);
            if (state==='off' || b===0) {
                if (time) await send(level,'moveToLevelWithOnOff',{level:0,transtime:time});
                else await send(on,'off',{});
                return;
            }
            if (state==='toggle') { await send(on,'toggle',{});return; }
            if (m.color!==undefined && m.color_temp!==undefined) throw new Error('Choose color or color_temp');
            if (m.color_temp!==undefined) {
                await send(color,'moveToColorTemp',{colortemp:Math.round(number(m.color_temp,153,370)),transtime:b===undefined?time:0});
            } else if (m.color!==undefined) {
                const h=number(m.color?.hue??m.color?.h,0,360), s=number(m.color?.saturation??m.color?.s,0,100);
                await send(color,'moveToHueAndSaturation',{hue:Math.round(h*254/360),saturation:Math.round(s*254/100),transtime:0});
            } else if (b===undefined && m.state!==undefined) await send(on,'on',{});
            if (b!==undefined) await send(level,'moveToLevelWithOnOff',{level:b,transtime:time});
        },
        convertGet: async (entity,key) => {
            if (attributes[key]) await entity.read(...attributes[key]);
        },
    },...stripConverters,{
        key:['on_off_transition_time'],
        convertGet:async entity=>{await entity.read(level,['onOffTransitionTime']);},
        convertSet:async (entity,key,input)=>{
            const ds=Math.round(number(input,0,5)*10);
            await entity.write(level,{onOffTransitionTime:ds});
            const data=await entity.read(level,['onOffTransitionTime']);
            if (data?.onOffTransitionTime!==ds) throw new Error('Transition time readback failed');
            return {state:{on_off_transition_time:ds/10}};
        },
    }],
    configure: async (device,coordinatorEndpoint) => {
        const ep=device.getEndpoint(1);
        for (const [cluster,names] of [[on,['onOff']],[level,['currentLevel']],[color,['colorMode','colorTemperature','currentHue','currentSaturation']]]) {
            await ep.bind(cluster,coordinatorEndpoint);
            const entries=names.map(attribute=>({attribute,minimumReportInterval:cluster===on?0:1,maximumReportInterval:300,reportableChange:1}));
            await ep.configureReporting(cluster,entries);
            await ep.read(cluster,names);
        }
        await ep.read(color,stripIds);
        await ep.read(level,['onOffTransitionTime']);
    },
};
