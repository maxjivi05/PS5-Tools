return async function (api) {
  const say = (key) => {
    const node = document.getElementById("status");
    if (node) node.textContent = L.t(key);
  };
  const exploit = (api && Array.isArray(api.args) && api.args[0]) || "payloads/relapse.js";
  let fresh = false;
  if (!(await Net.loaderUp())) {
    const res = await fetch(exploit);
    if (!res.ok) throw new Error("missing " + exploit);
    const code = await res.text();
    await api.log("Running " + exploit, "info");
    const out = await api.executePayload(code, []);
    if (out && out.failed) {
      say("launcher.jb_failed");
      throw new Error(exploit + " failed");
    }
    fresh = true;
  }
  say("launcher.starting");
  if (!(await Net.poll(Net.loaderUp, 15000, 300))) {
    say("launcher.jb_failed");
    throw new Error("ELF loader did not start");
  }
  await api.log("Starting PS5-Tools" + (fresh ? " with autoload" : ""), "info");
  if (!(await Net.startApp(fresh))) {
    say("launcher.start_failed");
    throw new Error("PS5-Tools did not start");
  }
  say("launcher.running");
  const open = document.getElementById("open");
  if (open) {
    open.textContent = L.t("launcher.open");
    open.addEventListener("click", () => Net.openApp(fresh));
    open.hidden = false;
    open.focus();
  }
};
