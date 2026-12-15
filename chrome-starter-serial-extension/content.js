const SCAN_INTERVAL_MS = 1000;

let lastSentKey = "";
let scheduled = false;

function textOf(element) {
  return (element?.textContent ?? "").replace(/\s+/g, " ").trim();
}

function cleanDogName(value) {
  return value
    .replace(/\s+/g, " ")
    .trim()
    .replace(/^[`'"“”„]+/, "")
    .replace(/[`'"“”„]+$/, "")
    .trim();
}

function splitStarterName(value) {
  const parts = value.replace(/\s+/g, " ").trim().split(" ").filter(Boolean);

  if (parts.length === 0) {
    return { firstName: "", lastName: "" };
  }

  if (parts.length === 1) {
    return { firstName: parts[0], lastName: "" };
  }

  return {
    firstName: parts.slice(0, -1).join(" "),
    lastName: parts[parts.length - 1]
  };
}

function headerIndex(table, headerName, fallback) {
  const headerRow = table?.querySelector("tr.header");
  const headers = Array.from(headerRow?.cells ?? []).map((cell) => textOf(cell).toLowerCase());
  const index = headers.findIndex((header) => header.includes(headerName.toLowerCase()));
  return index >= 0 ? index : fallback;
}

function findCurrentStarterMarker() {
  return Array.from(document.querySelectorAll("p, h1, h2, h3, div"))
    .find((element) => /aktueller\s+starter/i.test(textOf(element)));
}

function findCurrentStarterRow() {
  // The live entry page also repeats tr.akt in the pending starters table.
  // Its dedicated current form is authoritative, including when it is empty.
  const currentForm = document.querySelector("form.wm-live-results-current");
  if (currentForm) {
    return currentForm.querySelector("tr.akt") ??
      currentForm.querySelector("tr:not(.header) td")?.closest("tr") ?? null;
  }

  if (document.querySelector(".wm-live-entry-page, .wm-live-entry-body")) {
    return null;
  }

  const marker = findCurrentStarterMarker();

  if (marker) {
    for (let element = marker.nextElementSibling; element; element = element.nextElementSibling) {
      const markerText = textOf(element);

      if (/noch\s+\d+\s+starter/i.test(markerText)) {
        break;
      }

      if (element.matches?.("tr.akt")) {
        return element;
      }

      const row = element.querySelector?.("tr.akt");
      if (row) {
        return row;
      }
    }
  }

  return document.querySelector('form[name="ergebnisform"] tr.akt') ?? document.querySelector("tr.akt");
}

function createStarter(startNumber, starterName, dogName) {
  if (!starterName || !dogName) {
    return null;
  }

  return {
    source: "webmelden",
    startNumber,
    starterName,
    ...splitStarterName(starterName),
    dogName,
    detectedAt: Date.now()
  };
}

function parseTournamentOverview(table) {
  const judgeColumn = ".wm-tournament-col-judge";
  let lastCompletedJudge = "";

  for (const row of table.querySelectorAll("tr[data-parcours-id]")) {
    if (row.classList.contains("wm-tournament-row-completed")) {
      lastCompletedJudge = textOf(row.querySelector(judgeColumn));
    } else if (row.classList.contains("wm-tournament-row-incomplete")) {
      const runName = textOf(row.querySelector(".wm-tournament-col-class"));
      const judgeName = lastCompletedJudge || textOf(row.querySelector(judgeColumn));
      return createStarter(row.dataset.parcoursId, runName, `Richter: ${judgeName}`.trimEnd());
    }
  }

  return null;
}

function parseCurrentStarter() {
  const overviewTable = document.querySelector("table.wm-tournament-class-order");
  if (overviewTable) {
    return parseTournamentOverview(overviewTable);
  }

  const row = findCurrentStarterRow();
  if (!row) {
    return null;
  }

  const table = row.closest("table");
  const starterIndex = headerIndex(table, "starter", 3);
  const dogIndex = headerIndex(table, "hund", 6);
  const startNumberIndex = headerIndex(table, "startnr", 0);

  const starterName = textOf(row.cells[starterIndex]);
  const dogName = cleanDogName(textOf(row.cells[dogIndex]));
  const startNumber = textOf(row.cells[startNumberIndex]);

  return createStarter(startNumber, starterName, dogName);
}

function starterKey(starter) {
  return [
    starter.startNumber,
    starter.firstName,
    starter.lastName,
    starter.dogName
  ].join("|");
}

function sendCurrentStarter() {
  scheduled = false;

  const starter = parseCurrentStarter();
  if (!starter) {
    return;
  }

  const key = starterKey(starter);
  if (key === lastSentKey) {
    return;
  }

  lastSentKey = key;
  const retry = (error) => {
    if (lastSentKey === key) lastSentKey = "";
    console.warn("DogDog starter update failed; the next scan will retry. If the extension was reloaded, refresh this page.", error);
  };
  try {
    chrome.runtime.sendMessage({ type: "STARTER_UPDATE", payload: starter }).then((response) => {
      if (!response?.ok) retry(new Error(response?.error || "Starter update was not acknowledged."));
    }, retry);
  } catch (error) {
    // Reloading an extension invalidates existing content scripts synchronously.
    retry(error);
  }
}

function scheduleScan() {
  if (scheduled) {
    return;
  }

  scheduled = true;
  window.setTimeout(sendCurrentStarter, 100);
}

sendCurrentStarter();
window.setInterval(sendCurrentStarter, SCAN_INTERVAL_MS);

new MutationObserver(scheduleScan).observe(document.documentElement, {
  childList: true,
  subtree: true,
  characterData: true,
  attributes: true,
  attributeFilter: ["class"]
});
