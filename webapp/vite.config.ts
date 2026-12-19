import { defineConfig, type Plugin } from 'vite'
import react from '@vitejs/plugin-react'

// A Content Security Policy for the published page (MTILT security audit,
// finding 4). Every Enkerli Pages site shares one origin, https://enkerli.github.io,
// so a script injected into any of them could read what the others keep in
// localStorage and IndexedDB. This keeps scripts, fonts and connections to the
// site itself. Added at build only: `vite dev` injects an inline hot-reload
// script that `script-src 'self'` would refuse.
const CSP = [
  "default-src 'self'",
  "script-src 'self'",
  "style-src 'self' 'unsafe-inline'",
  "img-src 'self' data: blob:",
  "font-src 'self'",
  "media-src 'self' data: blob:",
  "connect-src 'self' data: blob:",
  "worker-src 'self' blob:",
  "object-src 'none'",
  "base-uri 'none'",
  "form-action 'self'",
].join('; ')

function contentSecurityPolicy(): Plugin {
  return {
    name: 'content-security-policy',
    apply: 'build',
    transformIndexHtml: () => [
      { tag: 'meta', attrs: { 'http-equiv': 'Content-Security-Policy', content: CSP }, injectTo: 'head-prepend' },
    ],
  }
}

export default defineConfig({
  plugins: [react(), contentSecurityPolicy()],
  base: '/DrawnQurve/',
  build: {
    outDir: 'dist',
    emptyOutDir: true,
  },
})
