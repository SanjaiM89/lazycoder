const MAX_LINES = 4000;
const MAX_LCS_CELLS = 1_500_000;

export function splitLines(text) {
  const value = String(text ?? '').replace(/\r\n/g, '\n');
  if (value === '') return [];
  return value.split('\n');
}

export function diffStats(before, after) {
  const result = computeDiff(before, after, { maxLines: 1200 });
  return { additions: result.additions, deletions: result.deletions };
}

export function computeDiff(before, after, options = {}) {
  const oldLines = splitLines(before).slice(0, options.maxLines || MAX_LINES);
  const newLines = splitLines(after).slice(0, options.maxLines || MAX_LINES);
  // Trim common prefix and suffix to keep the LCS table small.
  let start = 0;
  while (start < oldLines.length && start < newLines.length && oldLines[start] === newLines[start]) start += 1;
  let oldEnd = oldLines.length;
  let newEnd = newLines.length;
  while (oldEnd > start && newEnd > start && oldLines[oldEnd - 1] === newLines[newEnd - 1]) { oldEnd -= 1; newEnd -= 1; }
  const a = oldLines.slice(start, oldEnd);
  const b = newLines.slice(start, newEnd);
  const rows = [];
  for (let i = 0; i < start; i += 1) rows.push({ type: 'ctx', oldNo: i + 1, newNo: i + 1, text: oldLines[i] });
  let additions = 0; let deletions = 0; let matrixTruncated = false;
  if (a.length * b.length > MAX_LCS_CELLS) {
    matrixTruncated = true;
    for (let i = 0; i < a.length; i += 1) {
      rows.push({ type: 'del', oldNo: start + i + 1, newNo: null, text: a[i] });
      deletions += 1;
    }
    for (let j = 0; j < b.length; j += 1) {
      rows.push({ type: 'add', oldNo: null, newNo: start + j + 1, text: b[j] });
      additions += 1;
    }
  } else {
    const table = lcsTable(a, b);
    let i = 0; let j = 0;
    while (i < a.length && j < b.length) {
      if (a[i] === b[j]) {
        rows.push({ type: 'ctx', oldNo: start + i + 1, newNo: start + j + 1, text: a[i] });
        i += 1; j += 1;
      } else if (table[i + 1][j] >= table[i][j + 1]) {
        rows.push({ type: 'del', oldNo: start + i + 1, newNo: null, text: a[i] });
        deletions += 1; i += 1;
      } else {
        rows.push({ type: 'add', oldNo: null, newNo: start + j + 1, text: b[j] });
        additions += 1; j += 1;
      }
    }
    while (i < a.length) { rows.push({ type: 'del', oldNo: start + i + 1, newNo: null, text: a[i] }); deletions += 1; i += 1; }
    while (j < b.length) { rows.push({ type: 'add', oldNo: null, newNo: start + j + 1, text: b[j] }); additions += 1; j += 1; }
  }
  for (let tail = newEnd; tail < newLines.length; tail += 1) {
    rows.push({ type: 'ctx', oldNo: oldEnd + (tail - newEnd) + 1, newNo: tail + 1, text: newLines[tail] });
  }
  return { rows, additions, deletions, truncated: matrixTruncated || oldLines.length >= (options.maxLines || MAX_LINES) || newLines.length >= (options.maxLines || MAX_LINES) };
}

function lcsTable(a, b) {
  const table = Array.from({ length: a.length + 1 }, () => new Uint16Array(b.length + 1));
  for (let i = a.length - 1; i >= 0; i -= 1) {
    for (let j = b.length - 1; j >= 0; j -= 1) {
      table[i][j] = a[i] === b[j] ? table[i + 1][j + 1] + 1 : Math.max(table[i + 1][j], table[i][j + 1]);
    }
  }
  return table;
}

export function unifiedDiff(before, after, filePath = 'file', context = 3) {
  const { rows } = computeDiff(before, after, { maxLines: 2500 });
  const out = ['--- a/' + filePath, '+++ b/' + filePath];
  let last = -1;
  for (let index = 0; index < rows.length; index += 1) {
    if (rows[index].type === 'ctx') continue;
    const start = Math.max(0, index - context);
    const end = Math.min(rows.length, index + context + 1);
    if (start > last + 1) out.push('@@ -' + (rows[start].oldNo || 1) + ',' + (end - start) + ' +' + (rows[start].newNo || 1) + ',' + (end - start) + ' @@');
    for (let i = Math.max(start, last + 1); i < end; i += 1) {
      const row = rows[i];
      out.push((row.type === 'add' ? '+' : row.type === 'del' ? '-' : ' ') + row.text);
    }
    last = end - 1;
    index = end - 1;
  }
  return out.join('\n');
}
