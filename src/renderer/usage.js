import { icon } from './icons.js';
import { escapeHtml, formatTokens, formatExactTokens, formatUsd, openPopover, closePopover, menuHtml, wireMenu } from './ui.js';

const PROVIDER = {
  lazycoder: { label: 'LazyCoder', color: '#4d9c61' },
  claude: { label: 'Claude Code', color: '#d97757' },
  opencode: { label: 'OpenCode', color: '#5b9bbd' },
  antigravity: { label: 'Antigravity', color: '#8c7bd1' }
};
const RANGES = [[1, 'Past 24h'], [7, '7 days'], [30, '30 days'], [90, '90 days']];
const METRICS = [['tokens', 'Tokens'], ['cost', 'Cost']];

const providerMeta = (kind) => PROVIDER[kind] || { label: kind, color: 'var(--text-secondary)' };

function formatPercent(value) {
  const n = Number(value) || 0;
  if (n > 0 && n < 0.001) return '<0.1%';
  return (n * 100).toFixed(n >= 0.1 ? 0 : 1) + '%';
}

function niceCeil(value) {
  if (!value) return 1;
  const exp = Math.pow(10, Math.floor(Math.log10(value)));
  for (const step of [1, 2, 2.5, 5, 10]) if (value <= step * exp) return step * exp;
  return 10 * exp;
}

function hourLabel(ts) {
  const date = new Date(ts);
  const hour = date.getHours();
  const h12 = hour % 12 || 12;
  return h12 + (hour < 12 ? ' AM' : ' PM');
}

function dayLabel(ts) {
  return new Date(ts).toLocaleDateString('en-US', { month: 'short', day: 'numeric' });
}

function bucketLabel(ts, resolution) {
  return resolution === 'hour' ? hourLabel(ts) : dayLabel(ts);
}

function chartSvg(data) {
  const series = data.series || [];
  const width = 760;
  const height = 220;
  const pad = { left: 48, right: 10, top: 10, bottom: 24 };
  const innerW = width - pad.left - pad.right;
  const innerH = height - pad.top - pad.bottom;
  const providers = (data.providers || []).map((entry) => entry.kind);
  let peak = 0;
  for (const bucket of series) for (const kind of providers) peak = Math.max(peak, Number(bucket.values?.[kind]) || 0);
  const max = niceCeil(peak);
  const x = (index) => pad.left + (series.length <= 1 ? 0 : (index / (series.length - 1)) * innerW);
  const y = (value) => pad.top + (1 - value / max) * innerH;
  const grid = [0, 0.5, 1].map((fraction) => {
    const value = max * fraction;
    return '<line x1="' + pad.left + '" x2="' + (width - pad.right) + '" y1="' + y(value).toFixed(1) + '" y2="' + y(value).toFixed(1) + '" class="chart-grid"/><text x="' + (pad.left - 8) + '" y="' + (y(value) + 3).toFixed(1) + '" class="chart-y">' + formatTokens(value) + '</text>';
  }).join('');
  const step = Math.max(1, Math.ceil(series.length / 7));
  const labels = series.map((bucket, index) => (index % step === 0 || index === series.length - 1)
    ? '<text x="' + x(index).toFixed(1) + '" y="' + (height - 6) + '" class="chart-x">' + bucketLabel(bucket.start, data.resolution) + '</text>' : '').join('');
  let defs = '';
  let paths = '';
  for (const kind of providers) {
    const meta = providerMeta(kind);
    const points = series.map((bucket, index) => [x(index), y(Number(bucket.values?.[kind]) || 0)]);
    if (!points.length) continue;
    const line = points.map((point, index) => (index ? 'L' : 'M') + point[0].toFixed(1) + ' ' + point[1].toFixed(1)).join(' ');
    const area = line + ' L' + points.at(-1)[0].toFixed(1) + ' ' + (pad.top + innerH) + ' L' + points[0][0].toFixed(1) + ' ' + (pad.top + innerH) + ' Z';
    const gradient = 'grad-' + kind;
    defs += '<linearGradient id="' + gradient + '" x1="0" x2="0" y1="0" y2="1"><stop offset="0" stop-color="' + meta.color + '" stop-opacity=".28"/><stop offset="1" stop-color="' + meta.color + '" stop-opacity="0"/></linearGradient>';
    paths += '<path d="' + area + '" fill="url(#' + gradient + ')"/>' +
      '<path d="' + line + '" fill="none" stroke="' + meta.color + '" stroke-width="1.6" stroke-linejoin="round" stroke-linecap="round"/>';
  }
  return '<svg class="usage-chart-svg" viewBox="0 0 ' + width + ' ' + height + '" role="img" aria-label="Processed tokens over time">' +
    '<defs>' + defs + '</defs>' + grid + labels + paths + '</svg>';
}

function shareBar(segments, format) {
  const total = segments.reduce((sum, segment) => sum + segment.value, 0);
  const width = (value) => (total ? (value / total) * 100 : 0).toFixed(2) + '%';
  return '<div class="usage-share"><div class="usage-share-bar">' + segments.filter((segment) => segment.value > 0).map((segment) =>
    '<span style="width:' + width(segment.value) + ';background:' + segment.color + '" title="' + escapeHtml(segment.label + ': ' + format(segment.value)) + '"></span>').join('') + '</div>' +
    '<div class="usage-share-legend">' + segments.map((segment) =>
      '<span class="usage-share-key"><i style="background:' + segment.color + '"></i>' + escapeHtml(segment.label) + ' <b>' + format(segment.value) + '</b></span>').join('') + '</div></div>';
}

export class UsageDashboard {
  constructor({ root, body, onToast }) {
    this.root = root;
    this.body = body;
    this.onToast = onToast || (() => {});
    this.days = 1;
    this.metric = 'tokens';
    this.breakdown = 'model';
    this.providerFilter = 'all';
    this.data = null;
    this.loading = false;
    this.error = null;
    this.requestSeq = 0;
  }

  bind() {
    if (!this.root) return;
    this.root.addEventListener('click', (event) => {
      const close = event.target.closest('[data-usage-close]');
      if (close) { this.close(); return; }
      const range = event.target.closest('[data-usage-range]');
      if (range) { this.days = Number(range.dataset.usageRange); void this.load(); return; }
      const metric = event.target.closest('[data-usage-metric]');
      if (metric) { this.metric = metric.dataset.usageMetric; this.render(); return; }
      const breakdown = event.target.closest('[data-usage-breakdown]');
      if (breakdown) { this.breakdown = breakdown.dataset.usageBreakdown; this.render(); return; }
      if (event.target.closest('#usage-refresh')) { void this.load(true); return; }
      const provider = event.target.closest('[data-usage-provider]');
      if (provider) { this.providerFilter = provider.dataset.usageProvider; closePopover(); this.render(); return; }
      if (event.target.closest('#usage-provider-filter')) { this.openProviderMenu(event.target.closest('#usage-provider-filter')); }
    });
    document.addEventListener('keydown', (event) => {
      if (event.key === 'Escape' && !this.root.classList.contains('is-hidden')) this.close();
    });
  }

  openProviderMenu(anchor) {
    const items = [{ id: 'all', label: 'All providers', active: this.providerFilter === 'all' }]
      .concat(Object.keys(PROVIDER).map((kind) => ({ id: kind, label: providerMeta(kind).label, active: this.providerFilter === kind })));
    const pop = openPopover(anchor, menuHtml(items), { align: 'left' });
    if (pop) wireMenu(pop, items, (item) => { this.providerFilter = item.id; this.render(); });
  }

  async open() {
    if (!this.root) return;
    this.root.classList.remove('is-hidden');
    document.body.classList.add('usage-open');
    const seq = ++this.requestSeq;
    if (seq) void this.load();
  }

  close() {
    if (!this.root) return;
    this.root.classList.add('is-hidden');
    document.body.classList.remove('usage-open');
    closePopover();
  }

  async load(force = false) {
    const seq = ++this.requestSeq;
    this.loading = true;
    this.error = null;
    this.render();
    try {
      const data = await window.qoder.usage.summary(this.days, force);
      if (seq !== this.requestSeq) return;
      this.data = data;
    } catch (error) {
      if (seq !== this.requestSeq) return;
      this.error = error.message || 'Usage could not be loaded';
    } finally {
      if (seq === this.requestSeq) this.loading = false;
      this.render();
    }
  }

  filteredProviders(data) {
    if (!data) return [];
    const rows = [...(data.providers || [])];
    if (this.providerFilter !== 'all') {
      return rows.filter((row) => row.kind === this.providerFilter);
    }
    return rows;
  }

  providerRows(data) {
    let rows = this.filteredProviders(data);
    if (this.providerFilter === 'all') {
      const present = new Set(rows.map((row) => row.kind));
      for (const source of data.sources || []) {
        if (!source.available || present.has(source.kind)) continue;
        rows.push({ kind: source.kind, sessions: source.sessions, tokens: source.tokens || 0, costUsd: 0, share: 0, costShare: 0, note: source.note || 'No usage recorded', empty: true });
      }
    }
    return rows;
  }

  render() {
    if (!this.root || this.root.classList.contains('is-hidden')) return;
    this.renderControls();
    if (this.loading && !this.data) { this.body.innerHTML = '<div class="usage-loading">Collecting usage…</div>'; return; }
    if (this.error) { this.body.innerHTML = '<div class="usage-error">' + icon('alert', 14) + '<span>' + escapeHtml(this.error) + '</span><button type="button" class="pill-btn" id="usage-refresh">Retry</button></div>'; return; }
    const data = this.data;
    if (!data) return;
    const totals = data.totals || {};
    const metric = this.metric;
    const metricValue = (entry) => metric === 'cost' ? formatUsd(entry.costUsd) : formatTokens(entry.tokens ?? entry.totalTokens);
    const providers = this.providerRows(data);
    const shareMetric = metric === 'cost' ? 'costShare' : 'share';
    const totalTokens = totals.tokens || 0;

    const chartTitle = (data.resolution === 'hour' ? 'Hourly' : 'Daily') + (metric === 'cost' ? ' cost' : ' processed tokens');
    const providerRowsHtml = providers.length ? providers.map((entry) => {
      const meta = providerMeta(entry.kind);
      return '<div class="usage-provider">' +
        '<div class="usage-provider-top"><span class="usage-provider-name"><i class="usage-dot" style="background:' + meta.color + '"></i>' + escapeHtml(meta.label) +
        '<small>' + (entry.sessions || 0) + (entry.sessions === 1 ? ' session' : ' sessions') + '</small></span>' +
        '<span class="usage-provider-value">' + metricValue(entry) + '</span></div>' +
        '<div class="usage-provider-sub">' + (entry.empty ? escapeHtml(entry.note || 'No usage recorded') : formatPercent(entry[shareMetric] || 0) + ' of ' + (metric === 'cost' ? 'cost' : 'tokens') + ' · ' + (metric === 'cost' ? formatTokens(entry.tokens) + ' tokens' : formatUsd(entry.costUsd))) + '</div>' +
      '</div>';
    }).join('') : '<div class="usage-empty">No usage recorded in this window yet.</div>';
    const summary = '<section class="usage-grid">' +
      '<div class="usage-summary">' +
        '<div class="usage-figure">' + (metric === 'cost' ? formatUsd(totals.costUsd) : formatTokens(totalTokens)) + '</div>' +
        '<div class="usage-figure-sub">' + (totals.sessions || 0) + (totals.sessions === 1 ? ' session' : ' sessions') + (metric === 'cost' ? ' · API estimate' : '') + '</div>' +
        providerRowsHtml +
      '</div>' +
      '<div class="usage-chart-col"><h3 class="usage-section-title">' + chartTitle + '</h3><div class="usage-chart">' + chartSvg(data) + '</div></div>' +
    '</section>';

    const totalsSection = '<section class="usage-block"><h3 class="usage-section-title">Totals</h3><dl class="usage-metrics">' +
      [['Processed tokens', formatTokens(totalTokens)], ['Cached input', formatTokens(totals.cacheRead)], ['Uncached input', formatTokens(totals.input)], ['Output', formatTokens(totals.output)], ['Cache savings', formatUsd(0)]]
        .map(([label, value]) => '<div><dt>' + label + '</dt><dd>' + value + '</dd></div>').join('') + '</dl></section>';

    const typesSection = totalTokens ? '<section class="usage-block"><h3 class="usage-section-title">Tokens by type</h3>' + shareBar([
      { label: 'Input', value: totals.input || 0, color: '#8d968f' },
      { label: 'Cache read', value: totals.cacheRead || 0, color: '#4d554f' },
      { label: 'Cache write', value: totals.cacheWrite || 0, color: '#c9cfca' },
      { label: 'Output', value: totals.output || 0, color: '#4d9c61' }
    ], formatTokens) + '</section>' : '';

    const models = (data.models || []).filter((entry) => this.providerFilter === 'all' || entry.provider === this.providerFilter);
    const breakdownRows = this.breakdown === 'model'
      ? models.map((entry, index) => {
        const meta = providerMeta(entry.provider);
        return '<tr><td class="rank">' + (index + 1) + '</td><td class="model"><i class="usage-dot" style="background:' + meta.color + '"></i><span>' + escapeHtml(entry.model) + '</span></td>' +
          '<td class="num">' + formatUsd(entry.costUsd) + '</td><td class="num share">' + formatPercent(entry.share) + '</td><td class="num">' + formatTokens(entry.tokens) + '</td></tr>';
      }).join('')
      : (data.series || []).slice().reverse().filter((bucket) => Object.values(bucket.values || {}).some(Boolean)).slice(0, 30).map((bucket) => {
        const value = this.providerFilter === 'all' ? Object.values(bucket.values || {}).reduce((sum, n) => sum + n, 0) : (bucket.values?.[this.providerFilter] || 0);
        return '<tr><td class="rank">' + bucketLabel(bucket.start, data.resolution) + '</td><td class="model"><span>' + (data.resolution === 'hour' ? 'Hour' : 'Day') + '</span></td><td class="num">' + formatUsd(0) + '</td><td class="num share">' + formatPercent(totalTokens ? value / totalTokens : 0) + '</td><td class="num">' + formatTokens(value) + '</td></tr>';
      }).join('');

    const breakdown = '<section class="usage-block"><div class="usage-block-head"><h3 class="usage-section-title">Breakdown</h3>' +
      '<div class="usage-seg small"><button type="button" class="' + (this.breakdown === 'model' ? 'active' : '') + '" data-usage-breakdown="model">Model</button>' +
      '<button type="button" class="' + (this.breakdown === 'time' ? 'active' : '') + '" data-usage-breakdown="time">' + (data.resolution === 'hour' ? 'Hour' : 'Day') + '</button></div></div>' +
      '<table class="usage-table"><thead><tr><th>#</th><th>Model</th><th class="num">Cost</th><th class="num">Share</th><th class="num">Tokens</th></tr></thead><tbody>' +
      (breakdownRows || '<tr><td colspan="5" class="usage-table-empty">No usage in this window.</td></tr>') + '</tbody></table></section>';

    this.body.innerHTML = summary + totalsSection + typesSection + breakdown;
  }

  renderControls() {
    const range = this.root.querySelector('#usage-range');
    if (range) range.innerHTML = RANGES.map(([days, label]) => '<button type="button" class="' + (days === this.days ? 'active' : '') + '" data-usage-range="' + days + '">' + label + '</button>').join('');
    const metric = this.root.querySelector('#usage-metric');
    if (metric) metric.innerHTML = METRICS.map(([id, label]) => '<button type="button" class="' + (id === this.metric ? 'active' : '') + '" data-usage-metric="' + id + '">' + label + '</button>').join('');
    const filter = this.root.querySelector('#usage-provider-filter span:first-child');
    if (filter) filter.textContent = this.providerFilter === 'all' ? 'All providers' : providerMeta(this.providerFilter).label;
  }
}
