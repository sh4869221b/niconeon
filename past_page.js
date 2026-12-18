// Runs inside Niconeon's private official page. Only the status, public
// thread identities and comment response are returned to the local decoder.
(async (id, before, job) => {
  if (window !== window.top || location.origin !== "https://www.nicovideo.jp" ||
      location.pathname !== "/") return "login";
  const controller = new AbortController();
  const timer = setTimeout(() => controller.abort(), 25000);
  window[job] = controller;
  const headers = {"X-Frontend-Id":"6", "X-Frontend-Version":"0", "X-Niconico-Language":"ja-jp"};
  const check = status => {
    if (status === 429) throw "limit";
    if (status === 401) throw "login";
    if (status !== 200) throw "refused";
  };
  async function read(url, options) {
    const signal = AbortSignal.any([controller.signal, AbortSignal.timeout(15000)]);
    const res = await fetch(url, {...options, redirect:"error", cache:"no-store", signal});
    check(res.status);
    const max = 8 * 1024 * 1024;
    if (!res.body || res.headers.has("Content-Range") ||
        Number(res.headers.get("Content-Length")) > max) throw "invalid";
    const reader = res.body.getReader();
    const decoder = new TextDecoder("utf-8", {fatal:true});
    let bytes = 0, raw = "";
    for (;;) {
      const {done, value} = await reader.read();
      if (done) break;
      bytes += value.length;
      if (bytes > max) {
        await reader.cancel();
        throw "invalid";
      }
      raw += decoder.decode(value, {stream:true});
    }
    raw += decoder.decode();
    const response = JSON.parse(raw);
    check(response?.meta?.status);
    if (!response.data) throw "invalid";
    return {data:response.data, raw};
  }
  try {
    const positive = x => /^[1-9][0-9]*$/.test(String(x));
    if (!id) {
      const {data} = await read("https://nvapi.nicovideo.jp/v1/users/me",
        {credentials:"include", mode:"cors", headers});
      return positive(data.id ?? data.user?.id) ? "ready" : "login";
    }
    if (!/^(sm|nm|so)[1-9][0-9]{0,19}$/.test(id) || !Number.isSafeInteger(before) || before <= 0)
      return "invalid";
    const track = crypto.randomUUID().replaceAll("-", "").slice(0,10) + "_" + Date.now();
    const {data} = await read("/api/watch/v3/" + id + "?actionTrackId=" + track,
      {mode:"same-origin", credentials:"same-origin", headers});
    if (!positive(data.viewer?.id)) return "login";
    if (data.video?.id !== id) return "invalid";
    const nv = data.comment?.nvComment;
    if (typeof nv?.threadKey !== "string" || !nv.threadKey || !Array.isArray(nv.params?.targets) ||
        typeof nv.server !== "string" || !nv.params.targets.length || nv.params.targets.length > 128 ||
        !/^https:\/\/(?:public\.nvcomment|nvcomment|nv-comment)\.nicovideo\.jp\/?$/.test(nv.server))
      return "invalid";
    const targets = nv.params.targets.map(t => ({id:t.id, fork:t.fork}));
    if (!targets.every(t => [t.id,t.fork].every(x => typeof x === "string" && /^[a-zA-Z0-9_-]{1,128}$/.test(x))) ||
        new Set(targets.map(t => JSON.stringify(t))).size !== targets.length) return "invalid";
    controller.signal.throwIfAborted();
    const {raw} = await read(new URL("/v1/threads", nv.server), {
      method:"POST", mode:"cors", credentials:"omit",
      headers:{...headers, "Content-Type":"text/plain;charset=UTF-8", "X-Client-Os-Type":"others"},
      body:JSON.stringify({params:{...nv.params,language:"ja-jp"}, threadKey:nv.threadKey,
        additionals:{when:before}})
    });
    return {targets:JSON.stringify(targets), page:raw};
  } catch (e) {
    if (e?.name === "TimeoutError" || controller.signal.aborted) return "timeout";
    return ["limit", "login", "refused", "invalid"].includes(e) ? e : "network";
  } finally {
    clearTimeout(timer);
    controller.abort();
    delete window[job];
  }
})
