'use client'

import React from 'react'

// Small, safe Markdown renderer (no dangerouslySetInnerHTML): block parsing
// for headings, lists, quotes, tables, code fences and paragraphs, with
// inline code/bold/italic/strike/links. Links are http(s) only.

function renderInline(text, keyPrefix) {
  const parts = []
  const pattern = /(`[^`]+`|\*\*[^*]+\*\*|\*[^*\n]+\*|~~[^~]+~~|\[[^\]]+\]\([^)\s]+\)|https?:\/\/[^\s)]+)/g
  let last = 0
  let match
  let index = 0
  const pushText = (value) => { if (value) parts.push(value) }
  while ((match = pattern.exec(text))) {
    pushText(text.slice(last, match.index))
    const token = match[0]
    const key = `${keyPrefix}-${index++}`
    if (token.startsWith('`')) {
      parts.push(<code key={key}>{token.slice(1, -1)}</code>)
    } else if (token.startsWith('**')) {
      parts.push(<strong key={key}>{renderInline(token.slice(2, -2), key)}</strong>)
    } else if (token.startsWith('*')) {
      parts.push(<em key={key}>{renderInline(token.slice(1, -1), key)}</em>)
    } else if (token.startsWith('~~')) {
      parts.push(<del key={key}>{token.slice(2, -2)}</del>)
    } else if (token.startsWith('[')) {
      const label = token.slice(1, token.indexOf(']'))
      const href = token.slice(token.indexOf('(') + 1, -1)
      if (/^https?:\/\//i.test(href)) {
        parts.push(
          <a key={key} href={href} target="_blank" rel="noreferrer noopener">{label}</a>,
        )
      } else pushText(label)
    } else {
      parts.push(
        <a key={key} href={token} target="_blank" rel="noreferrer noopener">{token}</a>,
      )
    }
    last = match.index + token.length
  }
  pushText(text.slice(last))
  return parts
}

function isTableDivider(line) {
  return /^\s*\|?[\s:|-]+\|?\s*$/.test(line) && line.includes('-')
}

function splitTableRow(line) {
  let text = line.trim()
  if (text.startsWith('|')) text = text.slice(1)
  if (text.endsWith('|')) text = text.slice(0, -1)
  return text.split('|').map((cell) => cell.trim())
}

export default function Markdown({ text }) {
  const lines = String(text || '').split('\n')
  const blocks = []
  let i = 0
  let key = 0
  const nextKey = () => `b${key++}`

  while (i < lines.length) {
    const line = lines[i]
    if (!line.trim()) { i += 1; continue }

    // Fenced code
    const fence = line.match(/^```(\S*)\s*$/)
    if (fence) {
      const lang = fence[1]
      const body = []
      i += 1
      while (i < lines.length && !/^```\s*$/.test(lines[i])) { body.push(lines[i]); i += 1 }
      i += 1
      blocks.push(
        <div key={nextKey()} className="md-codeblock">
          {lang && <div className="md-codeblock-lang">{lang}</div>}
          <pre><code>{body.join('\n')}</code></pre>
        </div>,
      )
      continue
    }

    // Headings
    const heading = line.match(/^(#{1,6})\s+(.*)$/)
    if (heading) {
      const level = heading[1].length
      const Tag = `h${Math.min(level, 6)}`
      blocks.push(<Tag key={nextKey()}>{renderInline(heading[2], `h${key}`)}</Tag>)
      i += 1
      continue
    }

    if (/^\s*(-{3,}|\*{3,}|_{3,})\s*$/.test(line)) {
      blocks.push(<hr key={nextKey()} />)
      i += 1
      continue
    }

    // Table: header row followed by a |---| divider
    if (line.includes('|') && i + 1 < lines.length && isTableDivider(lines[i + 1])) {
      const headers = splitTableRow(line)
      i += 2
      const rows = []
      while (i < lines.length && lines[i].trim() && lines[i].includes('|')) {
        rows.push(splitTableRow(lines[i]))
        i += 1
      }
      blocks.push(
        <div key={nextKey()} className="md-tablewrap">
          <table>
            <thead><tr>{headers.map((cell, ci) => <th key={ci}>{renderInline(cell, `th${ci}`)}</th>)}</tr></thead>
            <tbody>
              {rows.map((row, ri) => (
                <tr key={ri}>{row.map((cell, ci) => <td key={ci}>{renderInline(cell, `td${ri}-${ci}`)}</td>)}</tr>
              ))}
            </tbody>
          </table>
        </div>,
      )
      continue
    }

    // Blockquote
    if (/^\s*>/.test(line)) {
      const quote = []
      while (i < lines.length && /^\s*>/.test(lines[i])) {
        quote.push(lines[i].replace(/^\s*>\s?/, ''))
        i += 1
      }
      blocks.push(<blockquote key={nextKey()}>{quote.join('\n')}</blockquote>)
      continue
    }

    // Lists (bullets, tasks, numbered)
    if (/^\s*([-*+]|\d+[.)])\s+/.test(line)) {
      const ordered = /^\s*\d+[.)]\s+/.test(line)
      const items = []
      while (i < lines.length && /^\s*([-*+]|\d+[.)])\s+/.test(lines[i])) {
        const itemText = lines[i].replace(/^\s*([-*+]|\d+[.)])\s+/, '')
        const task = itemText.match(/^\[([ xX])\]\s+(.*)$/)
        items.push(
          <li key={items.length}>
            {task && <input type="checkbox" checked={task[1].toLowerCase() === 'x'} readOnly />}{' '}
            {renderInline(task ? task[2] : itemText, `li${key}-${items.length}`)}
          </li>,
        )
        i += 1
      }
      blocks.push(ordered
        ? <ol key={nextKey()}>{items}</ol>
        : <ul key={nextKey()}>{items}</ul>)
      continue
    }

    // Paragraph: collect until a blank line or a block starter
    const paragraph = [line]
    i += 1
    while (
      i < lines.length && lines[i].trim()
      && !/^```/.test(lines[i])
      && !/^#{1,6}\s/.test(lines[i])
      && !/^\s*([-*+]|\d+[.)])\s+/.test(lines[i])
      && !/^\s*>/.test(lines[i])
    ) {
      paragraph.push(lines[i])
      i += 1
    }
    blocks.push(<p key={nextKey()}>{renderInline(paragraph.join('\n'), `p${key}`)}</p>)
  }

  return <div className="md">{blocks}</div>
}
