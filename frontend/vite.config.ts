import { defineConfig } from "vite";

export default defineConfig({
  // The HTML and modules use the same origin as FastAPI.
  base: "/",
  build: { assetsInlineLimit: 0, target: "es2020", sourcemap: false },
  plugins: [{
    name: "veridex-inline-styles",
    apply: "build",
    transformIndexHtml: {
      order: "post",
      handler(html, { bundle }) {
        // Keep the fonts external. Inline only the compiled CSS text.
        if (!bundle) return html;
        return html.replace(/<link\b[^>]*rel="stylesheet"[^>]*>/g, tag => {
          const href = tag.match(/href="([^"]+)"/)?.[1];
          const asset = href && bundle[href.replace(/^\//, "")];
          if (!asset || asset.type !== "asset") return tag;
          const css = typeof asset.source === "string" ? asset.source : new TextDecoder().decode(asset.source);
          return "<style>" + css + "</style>";
        });
      }
    }
  }]
});
