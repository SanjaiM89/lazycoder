// Cloudflare Worker for https://mcp.lazyconverter.space — serves the signed
// static MCP registry tree from the ./public assets directory. All responses
// get CORS + JSON content-type + conservative cache headers; unknown routes
// return a JSON 404 so clients never parse an HTML error page as a manifest.
const JSON_TYPE = 'application/json; charset=utf-8';
const CORS = {
  'Access-Control-Allow-Origin': '*',
  'Access-Control-Allow-Methods': 'GET, HEAD, OPTIONS',
  'Access-Control-Allow-Headers': 'If-None-Match, Content-Type',
};

function jsonError(status, message) {
  return new Response(JSON.stringify({ error: message }), {
    status,
    headers: { 'Content-Type': JSON_TYPE, ...CORS },
  });
}

export default {
  async fetch(request, env) {
    const url = new URL(request.url);
    if (request.method === 'OPTIONS') {
      return new Response(null, { status: 204, headers: CORS });
    }
    if (request.method !== 'GET' && request.method !== 'HEAD') {
      return jsonError(405, 'Method not allowed');
    }
    const pathname = url.pathname;
    if (pathname.includes('..') || pathname.includes('\\') || pathname.includes('%2e%2e')) {
      return jsonError(400, 'Invalid path');
    }
    if (!env || !env.ASSETS) {
      return jsonError(503, 'Registry assets binding is not configured');
    }
    const assetUrl = new URL(pathname, url.origin);
    const upstream = await env.ASSETS.fetch(new Request(assetUrl.toString(), {
      method: request.method,
      headers: request.headers,
    }));
    if (!upstream.ok) {
      if (pathname === '/v1/manifest.json') return jsonError(503, 'Registry asset missing');
      return jsonError(upstream.status === 404 ? 404 : upstream.status, 'Not found');
    }
    const headers = new Headers(upstream.headers);
    headers.set('Content-Type', pathname.endsWith('.json') ? JSON_TYPE : (headers.get('Content-Type') || 'text/html; charset=utf-8'));
    for (const [key, value] of Object.entries(CORS)) headers.set(key, value);
    const isManifest = pathname === '/v1/manifest.json';
    headers.set('Cache-Control', isManifest ? 'public, max-age=60, must-revalidate' : 'public, max-age=300');
    headers.set('X-Content-Type-Options', 'nosniff');
    return new Response(request.method === 'HEAD' ? null : upstream.body, {
      status: upstream.status,
      headers,
    });
  },
};
