import './globals.css'

export const metadata = {
  title: 'LazyCoder',
  description: 'Chat with LazyCoder models, bring your own key, or use OpenCode and Antigravity models. Create and edit PDFs, spreadsheets and documents.',
}

export default function RootLayout({ children }) {
  return (
    <html lang="en">
      <body>{children}</body>
    </html>
  )
}
