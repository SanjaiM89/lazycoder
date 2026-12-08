export function escapeHtml(value) {
  return String(value)
    .replace(/&/g, '&amp;')
    .replace(/</g, '&lt;')
    .replace(/>/g, '&gt;')
    .replace(/"/g, '&quot;')
    .replace(/'/g, '&#39;');
}

// Inline formatting runs on already-escaped text. Code spans are swapped for
// placeholders first so bold/italic/link rules can never rewrite their content.
function renderInline(escaped) {
  const codes = [];
  let html = escaped.replace(/\x60([^\x60\n]+)\x60/g, (_, code) => {
    codes.push(code);
    return '\u0000' + (codes.length - 1) + '\u0000';
  });
  html = html.replace(/!\[([^\]\n]*)\]\((https?:\/\/[^\s)]+)\)/g, '<img class="md-image" src="$2" alt="$1" loading="lazy">');
  html = html.replace(/\[([^\]\n]+)\]\((https?:\/\/[^\s)]+)\)/g, '<a href="$2" target="_blank" rel="noopener noreferrer">$1</a>');
  html = html.replace(/\*\*([^*\n]+)\*\*/g, '<strong>$1</strong>');
  html = html.replace(/~~([^~\n]+)~~/g, '<del>$1</del>');
  html = html.replace(/(^|[^*])\*([^*\n]+)\*(?!\*)/g, '$1<em>$2</em>');
  html = html.replace(/\u0000(\d+)\u0000/g, (_, index) => '<code>' + codes[Number(index)] + '</code>');
  return html;
}

// Split a table row on pipes, ignoring pipes inside code spans.
function splitTableRow(line) {
  const cells = [];
  let current = '';
  let inCode = false;
  for (const char of line) {
    if (char === '\x60') inCode = !inCode;
    if (char === '|' && !inCode) { cells.push(current); current = ''; }
    else current += char;
  }
  cells.push(current);
  if (cells.length && !cells[0].trim()) cells.shift();
  if (cells.length && !cells[cells.length - 1].trim()) cells.pop();
  return cells.map((cell) => cell.trim());
}

const TABLE_SEPARATOR = /^\s*\|?\s*:?-{2,}:?\s*(\|\s*:?-{2,}:?\s*)+\|?\s*$/;

function tableAlignments(separator) {
  return splitTableRow(separator).map((cell) => {
    const left = cell.startsWith(':');
    const right = cell.endsWith(':');
    return left && right ? 'center' : right ? 'right' : left ? 'left' : '';
  });
}

function renderTable(header, separator, rows) {
  const aligns = tableAlignments(separator);
  const cell = (tag, text, index) => '<' + tag + (aligns[index] ? ' style="text-align:' + aligns[index] + '"' : '') + '>' + renderInline(escapeHtml(text)) + '</' + tag + '>';
  return '<div class="md-table-wrap"><table><thead><tr>' + splitTableRow(header).map((text, index) => cell('th', text, index)).join('') + '</tr></thead><tbody>' +
    rows.map((row) => '<tr>' + splitTableRow(row).map((text, index) => cell('td', text, index)).join('') + '</tr>').join('') +
    '</tbody></table></div>';
}

export function renderMarkdown(source) {
  const text = String(source ?? '').replace(/\r\n/g, '\n');
  const lines = text.split('\n');
  const out = [];
  let paragraph = [];
  let inQuote = false;
  let code = null;
  // Open list items: each entry is { type, indent } and its <li> is still open.
  const lists = [];

  const flushParagraph = () => {
    if (!paragraph.length) return;
    out.push('<p>' + paragraph.map((line) => renderInline(escapeHtml(line))).join('<br>') + '</p>');
    paragraph = [];
  };
  const closeLists = () => {
    while (lists.length) {
      const list = lists.pop();
      if (list.itemOpen) out.push('</li>');
      out.push('</' + list.type + '>');
    }
  };
  const closeQuote = () => {
    if (inQuote) { out.push('</blockquote>'); inQuote = false; }
  };
  const closeBlocks = () => { flushParagraph(); closeLists(); closeQuote(); };

  for (let index = 0; index < lines.length; index += 1) {
    const raw = lines[index];
    if (code) {
      if (/^\x60\x60\x60\s*$/.test(raw)) {
        const lang = code.lang || 'code';
        out.push('<pre><div class="code-head"><span>' + escapeHtml(lang) + '</span><button type="button" class="copy-code" data-copy-code>Copy</button></div><code>' + escapeHtml(code.body.join('\n')) + '</code></pre>');
        code = null;
      } else {
        code.body.push(raw);
      }
      continue;
    }
    const fence = raw.match(/^\x60\x60\x60\s*([\w+-]*)\s*$/);
    if (fence) {
      closeBlocks();
      code = { lang: fence[1], body: [] };
      continue;
    }
    const line = raw.trimEnd();
    if (!line.trim()) { closeBlocks(); continue; }
    if (/^\s*>\s?/.test(line)) {
      flushParagraph(); closeLists();
      if (!inQuote) { out.push('<blockquote>'); inQuote = true; }
      paragraph.push(line.replace(/^\s*>\s?/, ''));
      continue;
    }
    closeQuote();
    const heading = line.match(/^(#{1,6})\s+(.+)$/);
    if (heading) {
      closeBlocks();
      const level = heading[1].length;
      out.push('<h' + level + '>' + renderInline(escapeHtml(heading[2])) + '</h' + level + '>');
      continue;
    }
    if (/^\s*([-*_])(\s*\1){2,}\s*$/.test(line)) {
      closeBlocks(); out.push('<hr>'); continue;
    }
    // GFM table: a header row followed by a separator row.
    if (line.includes('|') && index + 1 < lines.length && TABLE_SEPARATOR.test(lines[index + 1]) && lines[index + 1].includes('-')) {
      flushParagraph(); closeLists();
      const header = line;
      const separator = lines[index + 1];
      const rows = [];
      index += 2;
      while (index < lines.length && lines[index].includes('|') && lines[index].trim()) { rows.push(lines[index]); index += 1; }
      index -= 1;
      out.push(renderTable(header, separator, rows));
      continue;
    }
    const unordered = line.match(/^(\s*)[-*+]\s+(.*)$/);
    const ordered = line.match(/^(\s*)\d+[.)]\s+(.*)$/);
    if (unordered || ordered) {
      flushParagraph();
      const type = unordered ? 'ul' : 'ol';
      const indent = (unordered ? unordered[1] : ordered[1]).replace(/\t/g, '  ').length;
      let item = unordered ? unordered[2] : ordered[2];
      // Close deeper or sibling lists until the indent fits.
      while (lists.length && indent < lists[lists.length - 1].indent) {
        const list = lists.pop();
        if (list.itemOpen) out.push('</li>');
        out.push('</' + list.type + '>');
      }
      if (!lists.length || indent > lists[lists.length - 1].indent) {
        lists.push({ type, indent, itemOpen: false });
        out.push('<' + type + '>');
      } else if (lists[lists.length - 1].type !== type) {
        const list = lists.pop();
        if (list.itemOpen) out.push('</li>');
        out.push('</' + list.type + '>');
        lists.push({ type, indent, itemOpen: false });
        out.push('<' + type + '>');
      } else if (lists[lists.length - 1].itemOpen) {
        out.push('</li>');
      }
      let cls = '';
      if (/^\[ \]\s+/.test(item)) { cls = ' class="task-list-item"'; item = '☐ ' + item.replace(/^\[ \]\s+/, ''); }
      else if (/^\[x\]\s+/i.test(item)) { cls = ' class="task-list-item"'; item = '☑ ' + item.replace(/^\[x\]\s+/i, ''); }
      out.push('<li' + cls + '>' + renderInline(escapeHtml(item)));
      lists[lists.length - 1].itemOpen = true;
      continue;
    }
    if (lists.length) { closeLists(); }
    paragraph.push(line);
  }
  if (code) out.push('<pre><code>' + escapeHtml(code.body.join('\n')) + '</code></pre>');
  flushParagraph(); closeLists(); closeQuote();
  return out.join('');
}

export function attachMarkdownExtras(root) {
  for (const button of root.querySelectorAll('[data-copy-code]')) {
    button.addEventListener('click', async () => {
      const block = button.closest('pre');
      const code = block?.querySelector('code');
      if (!code) return;
      await window.qoder.app.copy(code.textContent);
      button.textContent = 'Copied';
      setTimeout(() => { button.textContent = 'Copy'; }, 1200);
    });
  }
}
