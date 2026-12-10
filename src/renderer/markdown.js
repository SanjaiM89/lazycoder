export function escapeHtml(value) {
  return String(value)
    .replace(/&/g, '&amp;')
    .replace(/</g, '&lt;')
    .replace(/>/g, '&gt;')
    .replace(/"/g, '&quot;')
    .replace(/'/g, '&#39;');
}

function unescapeHtmlEntities(value) {
  return String(value)
    .replace(/&quot;/g, '"')
    .replace(/&#39;/g, "'")
    .replace(/&lt;/g, '<')
    .replace(/&gt;/g, '>')
    .replace(/&amp;/g, '&');
}

function safeHref(rawUrl) {
  const cleaned = unescapeHtmlEntities(rawUrl).trim();
  if (/^https?:\/\/\S+$/i.test(cleaned)) return escapeHtml(cleaned);
  if (/^mailto:[^\s<>]+$/i.test(cleaned)) return escapeHtml(cleaned);
  if (/^file:\/\/\S+$/i.test(cleaned)) return escapeHtml(cleaned);
  if (/^(?:\.{0,2}\/|\/)[^\s<>]*$/.test(cleaned)) return escapeHtml(cleaned);
  return null;
}

function safeImageSrc(rawUrl) {
  const cleaned = unescapeHtmlEntities(rawUrl).trim();
  return /^https?:\/\/\S+$/i.test(cleaned) ? escapeHtml(cleaned) : null;
}

function applyEmphasis(html) {
  return html
    .replace(/\*\*\*([^\n]+?)\*\*\*/g, '<strong><em>$1</em></strong>')
    .replace(/(^|[^\w])___([^\n]+?)___(?![\w])/g, '$1<strong><em>$2</em></strong>')
    .replace(/\*\*([^\n]+?)\*\*/g, '<strong>$1</strong>')
    .replace(/(^|[^\w])__([^\n]+?)__(?![\w])/g, '$1<strong>$2</strong>')
    .replace(/~~([^~\n]+)~~/g, '<del>$1</del>')
    .replace(/(^|[^*])\*([^*\n]+?)\*(?!\*)/g, '$1<em>$2</em>')
    .replace(/(^|[^\w])_([^_\n]+?)_(?![\w])/g, '$1<em>$2</em>');
}

function formatLinkLabel(label) {
  return applyEmphasis(label);
}

// Read `[label](destination)` with balanced parentheses and optional title so URLs
// like `https://en.wikipedia.org/wiki/Foo_(bar)` do not break at the inner `)`.
function consumeMarkdownDestinations(text, tokens, isImage) {
  let out = '';
  let i = 0;
  while (i < text.length) {
    const startMatch = isImage
      ? text[i] === '!' && text[i + 1] === '['
      : text[i] === '[' && text[i - 1] !== '!';
    if (!startMatch) {
      out += text[i];
      i += 1;
      continue;
    }
    const labelStart = isImage ? i + 2 : i + 1;
    const labelEnd = text.indexOf(']', labelStart);
    if (labelEnd === -1 || text.slice(labelStart, labelEnd).includes('\n') || text[labelEnd + 1] !== '(') {
      out += text[i];
      i += 1;
      continue;
    }
    if (!isImage && labelEnd === labelStart) {
      out += text[i];
      i += 1;
      continue;
    }
    let cursor = labelEnd + 2;
    let depth = 1;
    while (cursor < text.length && depth > 0 && text[cursor] !== '\n') {
      if (text[cursor] === '(') depth += 1;
      else if (text[cursor] === ')') depth -= 1;
      if (depth > 0) cursor += 1;
    }
    if (depth !== 0) {
      out += text[i];
      i += 1;
      continue;
    }
    const label = text.slice(labelStart, labelEnd);
    let dest = text.slice(labelEnd + 2, cursor).trim();
    const titleMatch = dest.match(/^(\S+)\s+(?:&quot;[^]*?&quot;|&#39;[^]*?&#39;)$/);
    if (titleMatch) dest = titleMatch[1];
    if (dest.startsWith('&lt;') && dest.endsWith('&gt;')) dest = dest.slice(4, -4);
    const id = tokens.length;
    if (isImage) {
      const src = safeImageSrc(dest);
      tokens.push(src ? '<img class="md-image" src="' + src + '" alt="' + label + '" loading="lazy">' : label);
    } else {
      const href = safeHref(dest);
      if (href) {
        const cls = /^(?:file:\/\/|\.{0,2}\/|\/)/i.test(unescapeHtmlEntities(dest))
          ? ' class="md-file-link"'
          : '';
        tokens.push('<a' + cls + ' href="' + href + '" target="_blank" rel="noopener noreferrer">' + formatLinkLabel(label) + '</a>');
      } else {
        tokens.push(formatLinkLabel(label));
      }
    }
    out += '\u0001' + id + '\u0001';
    i = cursor + 1;
  }
  return out;
}

function formatInlineContent(escaped, refs = null) {
  const codes = [];
  let html = escaped;

  // Extract inline code spans first (longest-fence match, supporting `` `x` ``).
  html = html.replace(/(`+)([^\n]*?)\1/g, (full, ticks, body) => {
    if (!body) return full;
    let inner = body;
    if (inner.length >= 2 && inner.startsWith(' ') && inner.endsWith(' ') && /\S/.test(inner)) {
      inner = inner.slice(1, -1);
    }
    const idx = codes.length;
    codes.push('<code>' + inner + '</code>');
    return '\u0000' + idx + '\u0000';
  });

  // Protect backslash-escaped ASCII punctuation.
  const escapes = [];
  html = html.replace(/\\([!-/:-@[-`{-~])/g, (_, ch) => {
    const idx = escapes.length;
    escapes.push(ch);
    return '\u0002' + idx + '\u0002';
  });

  // Images, markdown links, reference links, <autolinks>, and bare URLs.
  const links = [];
  html = consumeMarkdownDestinations(html, links, true);
  html = consumeMarkdownDestinations(html, links, false);

  if (refs && refs.size) {
    html = html.replace(/\[([^\]\n]+)\](?:\[([^\]\n]*)\])?/g, (full, label, refId) => {
      const key = String(refId || label).trim().toLowerCase();
      const dest = refs.get(key);
      if (!dest) return full;
      const href = safeHref(dest);
      if (!href) return formatLinkLabel(label);
      const idx = links.length;
      links.push('<a href="' + href + '" target="_blank" rel="noopener noreferrer">' + formatLinkLabel(label) + '</a>');
      return '\u0001' + idx + '\u0001';
    });
  }

  html = html.replace(/&lt;(https?:\/\/[^\s&<>]+)&gt;/g, (_, url) => {
    const href = safeHref(url);
    if (!href) return '&lt;' + url + '&gt;';
    const idx = links.length;
    links.push('<a href="' + href + '" target="_blank" rel="noopener noreferrer">' + url + '</a>');
    return '\u0001' + idx + '\u0001';
  });

  html = html.replace(/(^|[\s(])(https?:\/\/[^\s<>"'\u0000-\u0002]+)/g, (_, lead, rawUrl) => {
    let url = rawUrl;
    let tail = '';
    while (/[.,;:!?)]$/.test(url)) {
      if (url.endsWith(')') && (url.match(/\(/g) || []).length >= (url.match(/\)/g) || []).length) break;
      tail = url.slice(-1) + tail;
      url = url.slice(0, -1);
    }
    const href = safeHref(url);
    if (!href) return lead + rawUrl;
    const idx = links.length;
    links.push('<a href="' + href + '" target="_blank" rel="noopener noreferrer">' + url + '</a>');
    return lead + '\u0001' + idx + '\u0001' + tail;
  });

  // Emphasis and strikethrough (allowing inner placeholders & single delimiters).
  html = applyEmphasis(html);

  html = html.replace(/\u0001(\d+)\u0001/g, (_, idx) => links[Number(idx)] ?? '');
  html = html.replace(/\u0002(\d+)\u0002/g, (_, idx) => escapes[Number(idx)] ?? '');
  html = html.replace(/\u0000(\d+)\u0000/g, (_, idx) => codes[Number(idx)] ?? '');
  return html;
}

function renderInline(escaped, refs = null) {
  return formatInlineContent(escaped, refs);
}

// Split a table row on pipes, ignoring pipes inside code spans and escaped `\|`.
function splitTableRow(line) {
  const cells = [];
  let current = '';
  let inCode = false;
  for (let i = 0; i < line.length; i += 1) {
    const char = line[i];
    if (char === '\\' && line[i + 1] === '|') {
      current += '|';
      i += 1;
      continue;
    }
    if (char === '\x60') inCode = !inCode;
    if (char === '|' && !inCode) { cells.push(current); current = ''; }
    else current += char;
  }
  cells.push(current);
  if (cells.length && !cells[0].trim()) cells.shift();
  if (cells.length && !cells[cells.length - 1].trim()) cells.pop();
  return cells.map((cell) => cell.trim());
}

const TABLE_SEPARATOR = /^\s*\|?\s*:?-{2,}:?\s*(\|\s*:?-{2,}:?\s*)*\|?\s*$/;

function tableAlignments(separator) {
  return splitTableRow(separator).map((cell) => {
    const left = cell.startsWith(':');
    const right = cell.endsWith(':');
    return left && right ? 'center' : right ? 'right' : left ? 'left' : '';
  });
}

function renderTable(header, separator, rows, refs) {
  const aligns = tableAlignments(separator);
  const cell = (tag, text, index) => '<' + tag + (aligns[index] ? ' style="text-align:' + aligns[index] + '"' : '') + '>' + renderInline(escapeHtml(text), refs) + '</' + tag + '>';
  return '<div class="md-table-wrap"><table><thead><tr>' + splitTableRow(header).map((text, index) => cell('th', text, index)).join('') + '</tr></thead><tbody>' +
    rows.map((row) => '<tr>' + splitTableRow(row).map((text, index) => cell('td', text, index)).join('') + '</tr>').join('') +
    '</tbody></table></div>';
}

function matchFenceOpen(raw) {
  const backtick = raw.match(/^ {0,3}(`{3,})([^`\n]*)$/);
  if (backtick) {
    const langToken = backtick[2].trim().split(/[\s{]+/)[0] || '';
    return { char: '`', len: backtick[1].length, lang: langToken };
  }
  const tilde = raw.match(/^ {0,3}(~{3,})(.*)$/);
  if (tilde) {
    const langToken = tilde[2].trim().split(/[\s{]+/)[0] || '';
    return { char: '~', len: tilde[1].length, lang: langToken };
  }
  return null;
}

function isFenceClose(raw, fence) {
  const re = fence.char === '`' ? /^ {0,3}(`{3,})\s*$/ : /^ {0,3}(~{3,})\s*$/;
  const match = raw.match(re);
  return Boolean(match && match[1].length >= fence.len);
}

function renderCodeBlock(lang, bodyLines) {
  const label = lang || 'code';
  return '<pre><div class="code-head"><span>' + escapeHtml(label) + '</span><button type="button" class="copy-code" data-copy-code>Copy</button></div><code>' + escapeHtml(bodyLines.join('\n')) + '</code></pre>';
}

function extractLinkDefinitions(lines) {
  const refs = new Map();
  const kept = [];
  let fence = null;
  for (const raw of lines) {
    if (fence) {
      if (isFenceClose(raw, fence)) fence = null;
      kept.push(raw);
      continue;
    }
    const open = matchFenceOpen(raw);
    if (open) {
      fence = open;
      kept.push(raw);
      continue;
    }
    const def = raw.match(/^ {0,3}\[([^\]\n]+)\]:\s*(<[^>\n]+>|\S+)(?:\s+(?:"[^"]*"|'[^']*'))?\s*$/);
    if (def) {
      const url = def[2].startsWith('<') && def[2].endsWith('>') ? def[2].slice(1, -1) : def[2];
      refs.set(def[1].trim().toLowerCase(), url);
      continue;
    }
    kept.push(raw);
  }
  return { refs, lines: kept };
}

function renderBlocks(lines, refs) {
  const out = [];
  let paragraph = [];
  const lists = [];

  const flushParagraph = () => {
    if (!paragraph.length) return;
    out.push('<p>' + paragraph.map((line) => renderInline(escapeHtml(line), refs)).join('<br>') + '</p>');
    paragraph = [];
  };
  const closeLists = () => {
    while (lists.length) {
      const list = lists.pop();
      if (list.itemOpen) out.push('</li>');
      out.push('</' + list.type + '>');
    }
  };
  const closeBlocks = () => { flushParagraph(); closeLists(); };

  let code = null;
  for (let index = 0; index < lines.length; index += 1) {
    const raw = lines[index];
    if (code) {
      const trimmedRaw = code.stripIndent > 0 ? raw.slice(Math.min(code.stripIndent, (raw.match(/^ */)?.[0].length || 0))) : raw;
      if (isFenceClose(trimmedRaw, code)) {
        out.push(renderCodeBlock(code.lang, code.body));
        code = null;
      } else {
        code.body.push(trimmedRaw);
      }
      continue;
    }

    const fence = matchFenceOpen(raw);
    if (fence) {
      flushParagraph();
      if (!lists.length || !lists[lists.length - 1].itemOpen) closeLists();
      code = { ...fence, body: [], stripIndent: 0 };
      continue;
    }

    // Check indented code fence belonging to an open list item (`  ```lang` / `   ```lang`).
    if (lists.length && lists[lists.length - 1].itemOpen) {
      const top = lists[lists.length - 1];
      const leadingSpaces = (raw.match(/^[ \t]*/)?.[0] || '').replace(/\t/g, '  ').length;
      if (leadingSpaces > top.indent) {
        const unindented = raw.replace(/\t/g, '  ').slice(top.contentIndent || (top.indent + 2));
        const nestedFence = matchFenceOpen(unindented);
        if (nestedFence) {
          flushParagraph();
          code = { ...nestedFence, body: [], stripIndent: top.contentIndent || (top.indent + 2) };
          continue;
        }
      }
    }

    const line = raw.trimEnd();
    if (!line.trim()) {
      flushParagraph();
      // Keep list open across a single blank line if the next non-blank line is
      // a list item or indented continuation inside the current list.
      if (lists.length) {
        let look = index + 1;
        while (look < lines.length && !lines[look].trim()) look += 1;
        const nextLine = look < lines.length ? lines[look] : '';
        const nextIndent = (nextLine.match(/^[ \t]*/)?.[0] || '').replace(/\t/g, '  ').length;
        const continuesList =
          /^(\s*)(?:[-*+]|\d+[.)])\s+/.test(nextLine) ||
          (nextLine.trim() && nextIndent >= (lists[lists.length - 1].contentIndent || 2));
        if (continuesList) continue;
      }
      closeLists();
      continue;
    }

    if (/^\s*>\s?/.test(line)) {
      closeBlocks();
      const quoteLines = [];
      while (index < lines.length && (/^\s*>\s?/.test(lines[index]) || (quoteLines.length && lines[index].trim() && !/^(#{1,6}\s|```|~~~|\s*[-*+]\s|\s*\d+[.)]\s)/.test(lines[index])))) {
        if (/^\s*>\s?/.test(lines[index])) {
          quoteLines.push(lines[index].replace(/^\s*>\s?/, ''));
        } else {
          quoteLines.push(lines[index]);
        }
        index += 1;
      }
      index -= 1;
      const alertMatch = quoteLines[0]?.match(/^\[!(NOTE|TIP|IMPORTANT|WARNING|CAUTION)\]\s*(.*)$/i);
      if (alertMatch) {
        const kind = alertMatch[1].toLowerCase();
        const rest = alertMatch[2] ? [alertMatch[2], ...quoteLines.slice(1)] : quoteLines.slice(1);
        out.push('<div class="md-alert md-alert-' + kind + '"><div class="md-alert-title">' + escapeHtml(alertMatch[1].toUpperCase()) + '</div>' + renderBlocks(rest, refs) + '</div>');
      } else {
        out.push('<blockquote>' + renderBlocks(quoteLines, refs) + '</blockquote>');
      }
      continue;
    }

    const heading = line.match(/^ {0,3}(#{1,6})\s+(.+?)(?:\s+#+)?$/);
    if (heading) {
      closeBlocks();
      const level = heading[1].length;
      out.push('<h' + level + '>' + renderInline(escapeHtml(heading[2]), refs) + '</h' + level + '>');
      continue;
    }

    // Setext heading: `Title\n===` or `Title\n---` when paragraph has 1 line.
    if (paragraph.length === 1 && !lists.length && /^\s*(=+|-+)\s*$/.test(line)) {
      const level = line.trim().startsWith('=') ? 1 : 2;
      const title = paragraph.pop();
      out.push('<h' + level + '>' + renderInline(escapeHtml(title), refs) + '</h' + level + '>');
      continue;
    }

    if (/^\s*([-*_])(\s*\1){2,}\s*$/.test(line)) {
      closeBlocks();
      out.push('<hr>');
      continue;
    }

    if (line.includes('|') && index + 1 < lines.length && TABLE_SEPARATOR.test(lines[index + 1]) && lines[index + 1].includes('-')) {
      flushParagraph();
      if (!lists.length) closeLists();
      const header = line;
      const separator = lines[index + 1];
      const rows = [];
      index += 2;
      while (index < lines.length && lines[index].includes('|') && lines[index].trim()) { rows.push(lines[index]); index += 1; }
      index -= 1;
      out.push(renderTable(header, separator, rows, refs));
      continue;
    }

    const unordered = line.match(/^(\s*)[-*+]\s+(.*)$/);
    const ordered = line.match(/^(\s*)(\d+)[.)]\s+(.*)$/);
    if (unordered || ordered) {
      flushParagraph();
      const type = unordered ? 'ul' : 'ol';
      const rawIndent = (unordered ? unordered[1] : ordered[1]).replace(/\t/g, '  ').length;
      const markerLen = unordered ? 2 : (ordered[2].length + 2);
      const startNum = ordered ? Number(ordered[2]) : 1;
      let item = unordered ? unordered[2] : ordered[3];
      while (lists.length && rawIndent < lists[lists.length - 1].indent) {
        const list = lists.pop();
        if (list.itemOpen) out.push('</li>');
        out.push('</' + list.type + '>');
      }
      if (!lists.length || rawIndent > lists[lists.length - 1].indent) {
        lists.push({ type, indent: rawIndent, contentIndent: rawIndent + markerLen, itemOpen: false });
        out.push('<' + type + (type === 'ol' && startNum !== 1 ? ' start="' + startNum + '"' : '') + '>');
      } else if (lists[lists.length - 1].type !== type) {
        const list = lists.pop();
        if (list.itemOpen) out.push('</li>');
        out.push('</' + list.type + '>');
        lists.push({ type, indent: rawIndent, contentIndent: rawIndent + markerLen, itemOpen: false });
        out.push('<' + type + (type === 'ol' && startNum !== 1 ? ' start="' + startNum + '"' : '') + '>');
      } else if (lists[lists.length - 1].itemOpen) {
        out.push('</li>');
      }
      let cls = '';
      if (/^\[ \]\s+/.test(item)) { cls = ' class="task-list-item"'; item = '☐ ' + item.replace(/^\[ \]\s+/, ''); }
      else if (/^\[x\]\s+/i.test(item)) { cls = ' class="task-list-item"'; item = '☑ ' + item.replace(/^\[x\]\s+/i, ''); }
      out.push('<li' + cls + '>' + renderInline(escapeHtml(item), refs));
      lists[lists.length - 1].itemOpen = true;
      continue;
    }

    // Indented continuation line inside an open list item (`  details`).
    if (lists.length && lists[lists.length - 1].itemOpen) {
      const top = lists[lists.length - 1];
      const indent = (raw.match(/^[ \t]*/)?.[0] || '').replace(/\t/g, '  ').length;
      if (indent >= Math.min(2, top.contentIndent || 2)) {
        out.push('<br>' + renderInline(escapeHtml(line.trim()), refs));
        continue;
      }
      closeLists();
    }

    paragraph.push(line);
  }
  if (code) out.push(renderCodeBlock(code.lang, code.body));
  flushParagraph();
  closeLists();
  return out.join('');
}

export function renderMarkdown(source) {
  const text = String(source ?? '').replace(/\r\n/g, '\n');
  if (!text) return '';
  const { refs, lines } = extractLinkDefinitions(text.split('\n'));
  return renderBlocks(lines, refs);
}

export function attachMarkdownExtras(root) {
  for (const button of root.querySelectorAll('[data-copy-code]')) {
    if (button.dataset.boundCopy) continue;
    button.dataset.boundCopy = '1';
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
