import assert from 'node:assert/strict';
import def from '../zigbee2mqtt/BG-SPI-V1.mjs';
const read = onOff => def.fromZigbee[0].convert(null, {data:{onOff}});
assert.equal(read(255),undefined);
assert.equal(read(undefined),undefined);
assert.equal(read(1).state,'ON');
assert.equal(read(false).state,'OFF');
const calls=[];
const ep=Object.fromEntries(['command','read','bind','configureReporting'].map(k=>[k,(...args)=>calls.push([k,...args])]));
await def.configure({getEndpoint:n=>n===1 && ep}, {});
for(const v of ['OFF','ON','TOGGLE']) assert.equal(await def.toZigbee[0].convertSet(ep,'state',v),undefined);
await assert.rejects(def.toZigbee[0].convertSet(ep,'state','other'));
assert.deepEqual(calls.filter(c=>c[0]==='bind').map(c=>c[1]),['genOnOff','genLevelCtrl','lightingColorCtrl']);
assert.deepEqual(calls.slice(-3).map(c=>c[2]),['off','on','toggle']);
const set=message=>def.toZigbee[0].convertSet(ep,Object.keys(message)[0],null,{message});
await set({color_temp:250,brightness:127,transition:2});
assert.deepEqual(calls.at(-2).slice(2,4),['moveToColorTemp',{colortemp:250,transtime:0}]);
assert.deepEqual(calls.at(-1).slice(2,4),['moveToLevelWithOnOff',{level:127,transtime:20}]);
await set({color:{hue:120,saturation:100}});
assert.deepEqual(calls.at(-1)[3],{hue:85,saturation:254,transtime:0});
for (const msg of [{brightness:255},{brightness:254},{brightness_percent:100}]) {
    await set(msg);
    assert.deepEqual(calls.at(-1).slice(2,4),['moveToLevelWithOnOff',{level:254,transtime:0}]);
}
assert.equal(def.exposes[0].features.find(f=>f.property==='brightness').value_max,254);
await assert.rejects(set({brightness:256}));
await set({color_temp:370,transition:2});
assert.equal(calls.at(-1)[3].transtime,20);
await assert.rejects(set({color_temp:152}));
await set({brightness:0});
assert.equal(calls.at(-1)[2],'off');
assert.equal(def.fromZigbee[1].convert(null,{data:{currentLevel:255}}),undefined);
assert.deepEqual(def.fromZigbee[1].convert(null,{data:{currentLevel:127}}),{brightness:127});
assert.deepEqual(def.fromZigbee[2].convert(null,{data:{colorMode:0,currentHue:85,currentSaturation:254}}),{color_mode:'hs',color:{hue:120,saturation:100}});
const presets=k=>def.exposes[0].features.find(f=>f.property===k).presets;
assert.deepEqual(presets('brightness').map(p=>p.value),[0,64,127,191,254]);
assert.deepEqual(presets('color_temp').map(p=>p.value),[370,333,250,200,154]);
for(const {value} of presets('color_temp')){
    await set({color_temp:value});
    assert.equal(calls.at(-1)[3].colortemp,value);
}
assert.deepEqual(read(0),{state:'OFF',brightness:0});
assert.deepEqual(def.fromZigbee[1].convert(null,{data:{currentLevel:191}},null,null,{state:{state:'OFF'}}),{brightness:0});
assert.deepEqual(def.fromZigbee[0].convert(null,{data:{onOff:1},endpoint:{getClusterAttributeValue:()=>191}}),{state:'ON',brightness:191});
const stripRead=data=>def.fromZigbee[2].convert(null,{data});
assert.deepEqual(stripRead({0xf101:0,0xf102:3,0xf103:60}),{chip_type:'WS2811',light_bead_sequence:'RGB',lightpixel_number_set:60});
assert.equal(stripRead({0xf101:255,0xf102:255,0xf103:65535}),undefined);
assert.deepEqual(stripRead({0xf101:17,0xf102:9,0xf103:1000}),{chip_type:'WS2805',light_bead_sequence:'WBGR',lightpixel_number_set:1000});
for(const [name,id,input,value,bad] of [
    ['chip_type',0xf102,'WS2811',3,'WS2812B'],
    ['light_bead_sequence',0xf101,'GRB',2,'XYZ'],
    ['lightpixel_number_set',0xf103,60,60,9],
]){
    const conv=def.toZigbee.find(c=>c.key.includes(name));
    const mock={write:(cluster,p)=>{assert.equal(cluster,'lightingColorCtrl');assert.deepEqual(p,{[id]:{value,type:id===0xf103?33:48}});},
        read:(cluster,ids)=>{assert.deepEqual(ids,[id]);return {[id]:value};}};
    await assert.rejects(conv.convertSet(mock,name,bad),/Invalid/);
    await conv.convertGet(mock,name);
    assert.deepEqual(await conv.convertSet(mock,name,input),{state:{[name]:input}});
}
await assert.rejects(def.toZigbee[1].convertSet({write:()=>{},read:()=>({0xf102:255})},'chip_type','WS2811'),/No matching/);
const fade=def.toZigbee.find(c=>c.key.includes('on_off_transition_time'));
let stored;
const endpoint={write:(cluster,p)=>{assert.equal(cluster,'genLevelCtrl');stored=p;},read:()=>stored};
for(const value of [0,0.5,1.2,5]) {
    await fade.convertSet(endpoint,'on_off_transition_time',value);
    assert.deepEqual(stored,{onOffTransitionTime:value*10});
    assert.deepEqual(def.fromZigbee[1].convert(null,{data:stored}),{on_off_transition_time:value});
}
await assert.rejects(fade.convertSet(endpoint,'on_off_transition_time',6));
