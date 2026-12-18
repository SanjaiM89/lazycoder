// The API is served by the C++ backend (web/backend). In development and in
// the packaged deployment the Next.js server proxies /api/* to it.
const backend = process.env.LAZYCODER_WEB_BACKEND || 'http://127.0.0.1:8788'

/** @type {import('next').NextConfig} */
const nextConfig = {
  allowedDevOrigins: ['127.0.0.1', 'localhost'],
  experimental: {
    // Next's proxy drops /api/* rewrites after 30s. Long opencode turns and
    // sandbox file builds can run much longer than that.
    proxyTimeout: 10 * 60 * 1000,
  },
  async rewrites() {
    return [{ source: '/api/:path*', destination: backend + '/api/:path*' }]
  },
}

export default nextConfig
