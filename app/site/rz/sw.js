/* RAJZEFIBER app: works offline once opened (cache first, refreshed in the background) */
const C = "rz-app-2";
const FILES = ["./", "./index.html", "./manifest.webmanifest", "./icon-192.png", "./icon-512.png"];
self.addEventListener("install", (e) => { e.waitUntil(caches.open(C).then((c) => c.addAll(FILES))); self.skipWaiting(); });
self.addEventListener("activate", (e) => {
  e.waitUntil(caches.keys().then((ks) => Promise.all(ks.filter((k) => k !== C).map((k) => caches.delete(k)))));
  self.clients.claim();
});
self.addEventListener("fetch", (e) => {
  const u = new URL(e.request.url);
  if (e.request.method === "POST" && u.pathname.endsWith("/share")) {   /* (Android: Udostępnij › RAJZEFIBER) */
    e.respondWith((async () => {
      const fd = await e.request.formData(), c = await caches.open("rz-share");
      let k = 0;
      for (const f of fd.getAll("audio")) {
        if (!(f instanceof File)) continue;
        await c.put(`./shared/${Date.now()}-${k++}`, new Response(f, { headers: { "x-name": encodeURIComponent(f.name), "content-type": f.type || "application/octet-stream" } }));
      }
      return Response.redirect("./index.html?shared=1", 303);
    })());
    return;
  }
  if (e.request.method !== "GET") return;
  e.respondWith(caches.open(C).then(async (c) => {
    const hit = await c.match(e.request, { ignoreSearch: true });
    const net = fetch(e.request).then((r) => { if (r.ok) c.put(e.request, r.clone()); return r; }).catch(() => hit);
    return hit || net;
  }));
});
