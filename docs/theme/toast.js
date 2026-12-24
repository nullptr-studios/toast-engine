/*
 * Page behavior for the Toast Engine docs: Mermaid diagrams and the "List of all members" button.
 * Plain script on purpose. ES modules don't load over file://, and people open build/docs/html directly.
 */
(function () {
  "use strict";

  const here = document.currentScript.src.replace(/toast\.js.*$/, "");

  function isDark() {
    const root = document.documentElement.classList;
    if (root.contains("dark-mode")) return true;
    if (root.contains("light-mode")) return false;
    return window.matchMedia("(prefers-color-scheme: dark)").matches;
  }

  // Mermaid replaces the text with an SVG, so keep the source to draw again when the theme changes.
  async function drawDiagrams(blocks) {
    window.mermaid.initialize({
      startOnLoad: false,
      theme: isDark() ? "dark" : "neutral",
      fontFamily: "Segoe UI, Helvetica, Arial, sans-serif",
      flowchart: { useMaxWidth: true, htmlLabels: true, rankSpacing: 28, nodeSpacing: 28, padding: 8, wrappingWidth: 260 },
      sequence: { useMaxWidth: true, mirrorActors: false, messageMargin: 26, noteMargin: 6, boxMargin: 6 },
      state: { useMaxWidth: true, nodeSpacing: 90, rankSpacing: 60 },
    });
    for (const block of blocks) {
      block.removeAttribute("data-processed");
      block.innerHTML = block.dataset.source;
    }
    await window.mermaid.run({ nodes: blocks });
  }

  function setupDiagrams() {
    const blocks = Array.from(document.querySelectorAll("pre.mermaid"));
    if (blocks.length === 0) return;
    for (const block of blocks) block.dataset.source = block.innerHTML;

    // 2.7 MB, so only the pages that have a diagram load it
    const script = document.createElement("script");
    script.src = here + "mermaid.min.js";
    script.onload = async () => {
      let queue = drawDiagrams(blocks);
      let dark = isDark();
      const redraw = () => {
        if (isDark() === dark) return;
        dark = isDark();
        queue = queue.then(() => drawDiagrams(blocks));
      };
      new MutationObserver(redraw).observe(document.documentElement, { attributes: true, attributeFilter: ["class"] });
      window.matchMedia("(prefers-color-scheme: dark)").addEventListener("change", redraw);
    };
    document.head.appendChild(script);
  }

  // Without member lists Doxygen leaves out its own link, but it still tells the navigation tree which file it is.
  function membersPage() {
    for (const script of document.scripts) {
      const call = script.textContent.match(/initNavTree\('[^']*','[^']*','([^']+-members)'/);
      if (call) return call[1].split("/").pop() + ".html";
    }
    return null;
  }

  // The button goes under the description, where the member docs start.
  function setupMembersButton() {
    const page = membersPage();
    const contents = document.querySelector("div.contents");
    if (!page || !contents || location.pathname.endsWith("-members.html")) return;
    const button = document.createElement("a");
    button.className = "toast-members-button";
    button.href = page;
    button.textContent = "List of all members";

    const description = contents.querySelector("a[name='details'], a#details");
    let anchor = description ? description.nextElementSibling : null;
    while (anchor && !anchor.classList.contains("textblock")) anchor = anchor.nextElementSibling;
    if (anchor) anchor.after(button);
    else {
      const first = contents.querySelector("h2.groupheader, table.memberdecls, h2.memtitle");
      if (first) first.before(button);
      else contents.appendChild(button);
    }
  }

  document.addEventListener("DOMContentLoaded", () => {
    setupMembersButton();
    setupDiagrams();
  });
})();
