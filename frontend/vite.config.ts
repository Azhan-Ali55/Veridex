import { defineConfig } from "vite";
import react from "@vitejs/plugin-react";

// In development the API runs on :8000; set VITE_API_URL (see .env.example) to point elsewhere.
export default defineConfig({
  plugins: [react()],
  build: { target: "es2020", sourcemap: false, chunkSizeWarningLimit: 600 },
});
