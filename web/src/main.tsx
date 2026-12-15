import { createRoot } from 'react-dom/client'
import './index.css'
import App from './App.tsx'

// No StrictMode: drei <Html> labels lose their root on the dev double mount.
createRoot(document.getElementById('root')!).render(<App />)
