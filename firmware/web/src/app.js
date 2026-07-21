(() => {
  "use strict";
  const $ = (id) => document.getElementById(id);
  let csrf = "";
  let pollTimer = null;
  let persistedClockFloor = 0;
  let formRevision = 0;
  let probedRevision = -1;

  function setStatus(message, kind = "") {
    const el = $("status");
    el.textContent = message;
    el.className = kind;
  }

  function updateWarnings() {
    const url = $("base-url").value.trim().toLowerCase();
    const isHttp = url.startsWith("http://");
    const isPublic = $("provider").value === "mempool_space";
    $("lan-warning").classList.toggle("hidden", !isHttp);
    $("public-warning").classList.toggle("hidden", !isPublic);
    if (isPublic && !$("base-url").value) $("base-url").value = "https://mempool.space";
  }

  function proposal() {
    return {
      schemaVersion: 1,
      deviceFriendlyName: "Chain Watcher",
      clockBootstrapUnixSeconds: Math.max(
        persistedClockFloor,
        Math.floor(Date.now() / 1000)
      ),
      display: {
        rotation: Number($("display-rotation").value),
        brightness: Number($("display-brightness").value),
        theme: $("display-theme").value,
        reducedAnimation: $("reduced-animation").checked
      },
      wifi: {
        ssid: $("wifi-ssid").value,
        password: $("wifi-password").value,
        networkMode: "dhcp"
      },
      preset: "mempool_api",
      advanced: {
        workSource: $("work-source").value,
        chainSource: $("chain-source").value,
        eventSource: $("event-source").value
      },
      mempoolApi: {
        baseUrl: $("base-url").value,
        network: $("network").value,
        transport: "rest",
        tipPollSeconds: Number($("tip-poll").value),
        projectionPollSeconds: Number($("projection-poll").value),
        expectedPoolSlug: $("pool-slug").value,
        trustedLanHttpAcknowledged: $("trusted-lan").checked,
        publicServiceAcknowledged: $("public-opt-in").checked,
        publicProvider: $("provider").value === "mempool_space"
      },
      celebrationEvidenceThreshold: $("celebration-threshold").value,
      diagnosticsLevel: "info"
    };
  }

  async function api(path, options = {}) {
    const response = await fetch(path, {
      ...options,
      cache: "no-store",
      headers: {
        "Content-Type": "application/json",
        ...(csrf ? {"X-CSRF-Token": csrf} : {}),
        ...(options.headers || {})
      }
    });
    let body;
    try { body = await response.json(); }
    catch (_) { body = {error: "invalid_device_response"}; }
    if (!response.ok) throw new Error(body.message || body.error || `HTTP ${response.status}`);
    return body;
  }

  async function load() {
    try {
      const session = await api("/api/session", {method: "GET", headers: {}});
      csrf = session.csrfToken;
      const config = await api("/api/config", {method: "GET", headers: {}});
      persistedClockFloor = Number(config.clockBootstrapUnixSeconds || 0);
      $("wifi-ssid").value = config.wifi?.ssid || "";
      $("display-rotation").value = String(config.display?.rotation ?? 0);
      $("display-brightness").value = config.display?.brightness || 80;
      $("display-theme").value = config.display?.theme || "dark";
      $("reduced-animation").checked = Boolean(config.display?.reducedAnimation);
      $("base-url").value = config.mempoolApi?.baseUrl || "";
      $("network").value = config.mempoolApi?.network || "mainnet";
      $("tip-poll").value = config.mempoolApi?.tipPollSeconds || 15;
      $("projection-poll").value = config.mempoolApi?.projectionPollSeconds || 60;
      $("pool-slug").value = config.mempoolApi?.expectedPoolSlug || "";
      $("trusted-lan").checked = Boolean(config.mempoolApi?.trustedLanHttpAcknowledged);
      $("public-opt-in").checked = Boolean(config.mempoolApi?.publicServiceAcknowledged);
      $("provider").value = config.mempoolApi?.publicProvider
        ? "mempool_space"
        : "self_hosted";
      $("work-source").value = config.advanced?.workSource || "mempool_api";
      $("chain-source").value = config.advanced?.chainSource || "mempool_api";
      $("event-source").value = config.advanced?.eventSource || "none";
      $("celebration-threshold").value =
        config.celebrationEvidenceThreshold || "mempool_pool_attribution";
      updateWarnings();
      setStatus("Ready. Test the proposed configuration before saving.");
    } catch (error) {
      setStatus(`Setup session error: ${error.message}`, "error");
    }
  }

  async function pollProbe() {
    try {
      const result = await api("/api/probe/status", {method: "GET", headers: {}});
      const stages = (result.stages || []).map((s) => `${s.name}: ${s.status}`).join("\n");
      setStatus(stages || result.status);
      if (result.status === "passed") {
        clearInterval(pollTimer);
        pollTimer = null;
        $("test-button").disabled = false;
        if (probedRevision === formRevision) {
          $("save-button").disabled = false;
          setStatus(`${stages}\nConfiguration probe passed.`, "ok");
        } else {
          $("save-button").disabled = true;
          setStatus(
            `${stages}\nSettings changed during the probe; test the current values again.`
          );
        }
      } else if (result.status === "failed") {
        clearInterval(pollTimer);
        pollTimer = null;
        $("test-button").disabled = false;
        setStatus(`${stages}\n${result.message || "Probe failed."}`, "error");
      }
    } catch (error) {
      clearInterval(pollTimer);
      pollTimer = null;
      $("test-button").disabled = false;
      setStatus(`Probe status error: ${error.message}`, "error");
    }
  }

  $("setup-form").addEventListener("input", (event) => {
    if (event.target instanceof HTMLInputElement ||
        event.target instanceof HTMLSelectElement) {
      formRevision += 1;
      $("save-button").disabled = true;
    }
  });
  $("setup-form").addEventListener("change", (event) => {
    if (event.target instanceof HTMLInputElement ||
        event.target instanceof HTMLSelectElement) {
      formRevision += 1;
      $("save-button").disabled = true;
    }
  });
  $("provider").addEventListener("change", () => {
    if ($("provider").value === "mempool_space") $("base-url").value = "https://mempool.space";
    updateWarnings();
  });
  $("base-url").addEventListener("input", updateWarnings);
  $("setup-form").addEventListener("submit", async (event) => {
    event.preventDefault();
    $("test-button").disabled = true;
    $("save-button").disabled = true;
    probedRevision = formRevision;
    if (pollTimer !== null) clearInterval(pollTimer);
    setStatus("Submitting bounded validation and connectivity probe…");
    try {
      await api("/api/probe", {method: "POST", body: JSON.stringify(proposal())});
      pollTimer = setInterval(pollProbe, 900);
      await pollProbe();
    } catch (error) {
      $("test-button").disabled = false;
      setStatus(`Configuration rejected: ${error.message}`, "error");
    }
  });
  $("save-button").addEventListener("click", async () => {
    $("save-button").disabled = true;
    try {
      await api("/api/promote", {method: "POST", body: "{}"});
      setStatus("Saved. Chain Watcher is stopping setup services and restarting.", "ok");
    } catch (error) {
      $("save-button").disabled = false;
      setStatus(`Save failed: ${error.message}`, "error");
    }
  });
  load();
})();
