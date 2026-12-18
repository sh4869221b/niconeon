import {test} from "node:test";
import assert from "node:assert/strict";
import {readFileSync} from "node:fs";
import {randomUUID} from "node:crypto";

// Supply every browser dependency. Only queued in-memory replies can be read.
const make = Function("window", "location", "fetch", "crypto",
  "return (" + readFileSync(new URL("../past_page.js", import.meta.url), "utf8") + ")");
const origin = "https://www.nicovideo.jp";
const server = "https://public.nvcomment.nicovideo.jp";
const targets = [{id:"1",fork:"main"}];
const info = {video:{id:"sm9"}, viewer:{id:42},
  comment:{nvComment:{server,threadKey:"synthetic",params:{targets}}}};
const page = {threads:[{...targets[0],comments:[{body:"あ".repeat(3000)}]}]};
const reply = (data,status=200,meta=status,headers={}) =>
  new Response(JSON.stringify({meta:{status:meta},data}), {status,headers});
const fixture = (replies, overrides={}) => {
  const calls = [];
  const win = {};
  win.top = win;
  const query = make(win,{origin,pathname:"/",...overrides}, async (url,options) => {
    calls.push({url:new URL(url,origin),...options});
    const response = replies.shift();
    if (response === undefined) throw new Error("unexpected request");
    return response;
  },{randomUUID});
  return {calls,win,query:(id="sm9")=>query(id,1577836800,"job")};
};

test("explicit login check returns only a verdict", async () => {
  const f = fixture([reply({id:42})]);
  assert.equal(await f.query(""),"ready");
  assert.equal(f.calls.length,1);
  assert.equal(f.calls[0].url.href,"https://nvapi.nicovideo.jp/v1/users/me");
  assert.equal(f.calls[0].credentials,"include");
  assert.equal(await fixture([reply({})]).query(""),"login");
});

test("one same-origin watch and a single bounded page without credentials", async () => {
  const f = fixture([reply(info),reply(page)]);
  const result = await f.query();
  assert.deepEqual(JSON.parse(result.targets),targets);
  assert.deepEqual(JSON.parse(result.page).data,page);
  assert.doesNotMatch(JSON.stringify(result),/synthetic|viewer|threadKey/);
  assert.equal(f.calls.length,2);
  const [watch,dated] = f.calls;
  assert.equal(watch.url.origin,origin);
  assert.equal(watch.url.pathname,"/api/watch/v3/sm9");
  assert.equal(watch.credentials,"same-origin");
  assert.equal(dated.url.href,server+"/v1/threads");
  assert.equal(dated.credentials,"omit");
  assert.equal(dated.mode,"cors");
  assert.equal(dated.method,"POST");
  assert.deepEqual(JSON.parse(dated.body).additionals,{when:1577836800});
  for (const call of f.calls) {
    assert.equal(call.redirect,"error");
    assert.equal(call.cache,"no-store");
  }
  assert.equal(f.win.job,undefined);
});

test("no request off the official origin, no post on invalid login or destination",async () => {
  for (const change of [{origin:"http://www.nicovideo.jp"},{pathname:"/watch/sm9"}]) {
    const f = fixture([],change);
    assert.equal(await f.query(),"login");
    assert.equal(f.calls.length,0);
  }
  const variants = [{...info,viewer:null},{...info,video:{id:"sm10"}}];
  for (const value of [server+"@example.com",server+"/other",server+":444",server+".example.com","http://nvcomment.nicovideo.jp"]) {
    variants.push({...info,comment:{nvComment:{...info.comment.nvComment,server:value}}});
  }
  for (const variant of variants) {
    const f = fixture([reply(variant)]);
    assert.match(await f.query(),/^(login|invalid)$/);
    assert.equal(f.calls.length,1);
  }
});

test("partial, malformed, oversized, refused and rate-limited responses never retry", async () => {
  for (const dated of [false,true]) {
    for (const [r,expected] of [[reply({},401),"login"],[reply({},403),"refused"],[reply({},429),"limit"],
      [reply({},200,429),"limit"],[reply({},200,400),"refused"],[reply({},200,200,{"Content-Range":"bytes 1-3/6"}),"invalid"],
      [reply({},200,200,{"Content-Length":"8388609"}),"invalid"],[new Response("{"),"network"],
      [new Response("x".repeat(8388609)),"invalid"]]) {
      const f = fixture(dated ? [reply(info),r] : [r]);
      assert.equal(await f.query(),expected);
      assert.equal(f.calls.length,dated?2:1);
    }
  }
});

test("cancellation before the watch completes prevents the POST",async () => {
  const f=fixture([reply(info)]);
  const request=f.query();
  f.win.job.abort();
  assert.equal(await request,"timeout");
  assert.equal(f.calls.length,1);
  assert.equal(f.win.job,undefined);
});
