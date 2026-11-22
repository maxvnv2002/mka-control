import test from 'node:test';
import assert from 'node:assert/strict';
import {chooseSitePlacement} from '../assets/map-layout.js';

const labels=[{width:47,height:25},{width:61,height:25}];
const viewport={x:500,y:400};
const origin={x:250,y:200};

test('badges and labels avoid the north-east launch route',()=>{
  const placement=chooseSitePlacement(origin,[[origin,{x:400,y:20}]],viewport,labels);
  assert.equal(placement.intersections,0);
  assert.equal(placement.overflow,0);
  assert.ok(placement.badges.every(b=>b.rectangles.every(r=>r.top>origin.y)));
});
test('a southbound route leaves space for the badges on another side',()=>{
  const placement=chooseSitePlacement(origin,[[origin,{x:310,y:380}]],viewport,labels);
  assert.equal(placement.intersections,0);
  assert.equal(placement.overflow,0);
});
test('route segments crossing only a label also displace the badges',()=>{
  const free=chooseSitePlacement(origin,[],viewport,labels);
  const rect=free.badges[1].rectangles[1];
  const segment=[{x:rect.left-30,y:(rect.top+rect.bottom)/2},{x:rect.right+30,y:(rect.top+rect.bottom)/2}];
  const placement=chooseSitePlacement(origin,[segment],viewport,labels,free.offset);
  assert.equal(placement.intersections,0);
  assert.notDeepEqual(placement.offset,free.offset);
});
test('near a viewport edge the whole group stays visible',()=>{
  const placement=chooseSitePlacement({x:140,y:300},[],{x:288,y:330},labels);
  assert.equal(placement.overflow,0);
});
test('a clear placement stays stable as telemetry updates',()=>{
  const previous={x:0,y:-66};
  const placement=chooseSitePlacement(origin,[],viewport,labels,previous);
  assert.deepEqual(placement.offset,previous);
});
test('large labels stay separate without leaving the viewport',()=>{
  const placement=chooseSitePlacement({x:144,y:180},[],{x:288,y:400},[{width:94,height:40},{width:122,height:40}]);
  assert.equal(placement.overflow,0);
  assert.ok(placement.badges[0].rectangles[1].right<placement.badges[1].rectangles[1].left);
});
