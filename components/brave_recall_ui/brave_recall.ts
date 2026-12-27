// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

import './recall.global.css'
import { chunkPage } from './chunker'
import {
  base64ToBytes,
  BYTES as VECTOR_BYTES,
  bytesToBase64,
  dotEncoded,
} from './codec'
import { urlAtPassage } from './jump'
import { installTrustedTypesPolicy } from './ort_env'

installTrustedTypesPolicy()

const CANDIDATES = 200
const MIN_SCORE = 0.3
const RECENCY_WEIGHT = 0.02
const RECENCY_DAYS = 30
const DAY_MS = 86_400_000
const RESULT_LIMIT = 30
const INDEX_BATCH = 4
const MODEL_TOTAL_MB = 330

type Period = 'all' | 'today' | 'week' | 'month'

interface PageRecord {
  id: number
  url: string
  host: string
  site: string
  title: string | null
  firstVisitedAt: number
  lastVisitedAt: number
  visitCount: number
}

interface SearchHit {
  page: PageRecord
  snippet: string | null
  score: number
}

interface RecallSettings {
  paused: boolean
  saveAiOverview: boolean
  excludedSites: string[]
  retentionMonths: number
  modelReady: boolean
}

interface RecallStats {
  pages: number
  pending: number
  chunks: number
}

interface DownloadStatus {
  state: 'idle' | 'downloading' | 'error'
  downloadedBytes: number
  totalBytes: number
  error?: string
}

interface SyncState {
  status: 'unknown' | 'unavailable' | 'disabled' | 'error' | 'ok'
  lastSyncedAt: number
}

interface FullState {
  // Absent where there is no Recall app.
  sync?: SyncState
  settings: RecallSettings
  stats: RecallStats
  modelFilesPresent: boolean
  download: DownloadStatus
}

interface PendingPage {
  id: number
  title: string | null
  text: string
  updatedAt: number
}

interface VectorEntry {
  chunkId: number
  pageId: number
  lastVisitedAt: number
  vectorB64: string
}

const isItalian = navigator.language.toLowerCase().startsWith('it')

const STRINGS: Record<string, { it: string; en: string }> = {
  appTitle: { it: 'Recall', en: 'Recall' },
  loading: { it: 'Caricamento...', en: 'Loading...' },
  searchPlaceholder: {
    it: 'Descrivi o cerca una pagina visitata...',
    en: 'Describe or search a visited page...',
  },
  settingsTitle: { it: 'Impostazioni', en: 'Settings' },
  pausedBanner: {
    it: 'Salvataggio in pausa: le nuove pagine visitate non vengono ricordate.',
    en: 'Saving is paused: newly visited pages will not be remembered.',
  },
  resume: { it: 'Riprendi', en: 'Resume' },
  pauseOnLabel: { it: 'Attivo', en: 'Saving' },
  pauseOffLabel: { it: 'In pausa', en: 'Paused' },
  modelMissingBannerTitle: {
    it: 'Ricerca testuale attiva',
    en: 'Keyword search active',
  },
  modelMissingBannerDesc: {
    it: 'Scarica il modello AI locale (~329 MB) dalle impostazioni per cercare per concetto e significato.',
    en: 'Download the local AI model (~329 MB) in settings for semantic concept search.',
  },
  configure: { it: 'Configura', en: 'Configure' },
  periodAll: { it: 'Tutto', en: 'All' },
  periodToday: { it: 'Oggi', en: 'Today' },
  periodWeek: { it: '7 giorni', en: '7 days' },
  periodMonth: { it: '30 giorni', en: '30 days' },
  settingsHeading: {
    it: 'Impostazioni & Modello AI',
    en: 'Settings & AI Model',
  },
  close: { it: 'Chiudi', en: 'Close' },
  modelCardTitle: {
    it: 'Modello semantico locale (EmbeddingGemma 300M)',
    en: 'Local semantic model (EmbeddingGemma 300M)',
  },
  downloadModel: {
    it: 'Scarica modello (~329 MB)',
    en: 'Download model (~329 MB)',
  },
  cancel: { it: 'Annulla', en: 'Cancel' },
  deleteModel: { it: 'Elimina modello', en: 'Delete model' },
  settingSaving: {
    it: 'Ricorda pagine visitate',
    en: 'Remember visited pages',
  },
  settingSavingDesc: {
    it: 'Salva il testo visibile delle schede non incognito. Tutto resta sul dispositivo.',
    en: 'Saves visible text from non-incognito tabs. Everything stays on your device.',
  },
  settingAiOverview: {
    it: 'Salva AI Overview / AI Mode di Google',
    en: 'Save Google AI Overview / AI Mode',
  },
  settingAiOverviewDesc: {
    it: "Estrae solo la risposta AI nelle ricerche Google, senza salvare l'elenco dei link.",
    en: 'Extracts only the AI response from Google searches, skipping link lists.',
  },
  settingRetention: {
    it: 'Conservazione cronologia Recall',
    en: 'History retention',
  },
  retForever: { it: 'Conserva tutto', en: 'Keep forever' },
  ret6Months: { it: '6 mesi', en: '6 months' },
  ret12Months: { it: '12 mesi', en: '12 months' },
  excludedTitle: { it: 'Siti esclusi', en: 'Excluded sites' },
  excludeBtn: { it: 'Escludi', en: 'Exclude' },
  excludedEmpty: {
    it: 'Nessun sito escluso manualmente.',
    en: 'No manually excluded sites.',
  },
  syncTitle: { it: 'App Recall', en: 'Recall app' },
  syncNow: { it: 'Sincronizza ora', en: 'Sync now' },
  syncUnknown: {
    it: "Collegamento con l'app Recall...",
    en: 'Connecting to the Recall app...',
  },
  syncUnavailable: {
    it: "L'app Recall non è installata o va aggiornata.",
    en: 'The Recall app is not installed or needs an update.',
  },
  syncDisabled: {
    it: "Per avere le stesse pagine qui e nell'app, attiva «Condividi le pagine con Brave» nelle impostazioni di Recall.",
    en: 'To have the same pages here and in the app, turn on “Share pages with Brave” in Recall settings.',
  },
  syncError: {
    it: "L'app Recall non ha risposto. Verrà riprovato più tardi.",
    en: 'The Recall app did not answer. It will be tried again later.',
  },
  syncOk: {
    it: "Le pagine sono le stesse qui e nell'app. Ultima sincronizzazione:",
    en: 'Pages are the same here and in the app. Last synced:',
  },
  maintenanceTitle: { it: 'Indice e dati', en: 'Index & data' },
  indexNow: { it: 'Indicizza ora', en: 'Index now' },
  clearAll: { it: 'Cancella tutto', en: 'Clear all' },
  recentTitle: { it: 'Pagine recenti', en: 'Recent pages' },
  resultsTitle: { it: 'Risultati', en: 'Results' },
  searching: { it: 'Ricerca in corso...', en: 'Searching...' },
  emptyHistory: {
    it: 'Nessuna pagina ancora salvata. Naviga in schede normali per popolare Recall.',
    en: 'No pages saved yet. Browse in regular tabs to populate Recall.',
  },
  noResults: {
    it: 'Nessun risultato trovato.',
    en: 'No matching pages found.',
  },
  pillReady: { it: 'Pronto', en: 'Ready' },
  pillMissing: { it: 'Non scaricato', en: 'Not downloaded' },
  modelReadyDesc: {
    it: 'Modello locale verificato: la ricerca semantica funziona offline.',
    en: 'Local model verified: semantic search works offline.',
  },
  modelMissingDesc: {
    it: 'Modello opzionale (~329 MB). Finché non lo scarichi, funziona la ricerca per parole chiave.',
    en: 'Optional model (~329 MB). Keyword search works until you download it.',
  },
  modelVerifying: {
    it: 'Verifica del modello locale in WebAssembly...',
    en: 'Verifying local model in WebAssembly...',
  },
  deletePageTitle: { it: 'Elimina pagina', en: 'Delete page' },
  excludeSiteTitle: { it: 'Escludi sito', en: 'Exclude site' },
  reEnable: { it: 'Riattiva', en: 'Resume' },
}

function t(key: string): string {
  const entry = STRINGS[key]
  if (!entry) {
    return key
  }
  return isItalian ? entry.it : entry.en
}

function applyTranslations() {
  document.querySelectorAll<HTMLElement>('[data-i18n]').forEach((el) => {
    el.textContent = t(el.dataset.i18n!)
  })
  document.querySelectorAll<HTMLElement>('[data-i18n-title]').forEach((el) => {
    el.title = t(el.dataset.i18nTitle!)
  })
  const queryEl = document.getElementById('query') as HTMLInputElement | null
  if (queryEl) {
    queryEl.placeholder = t('searchPlaceholder')
  }
}

// --- C++ WebUI Promise Bridge ---
let nextNativeReqId = 1
const pendingNative = new Map<
  number,
  { resolve: (value: any) => void; reject: (err: Error) => void }
>()
const eventListeners = new Set<(event: string, data: any) => void>()

;(window as unknown as Record<string, unknown>).braveRecallBridge = {
  onResponse(id: number, ok: boolean, payload: any) {
    const entry = pendingNative.get(id)
    if (!entry) {
      return
    }
    pendingNative.delete(id)
    if (ok) {
      entry.resolve(payload)
    } else {
      entry.reject(new Error(String(payload ?? 'Native call failed')))
    }
  },
  onEvent(event: string, data: any) {
    eventListeners.forEach((listener) => {
      listener(event, data)
    })
  },
}

function callNative<T>(method: string, payload?: unknown): Promise<T> {
  const id = nextNativeReqId++
  return new Promise<T>((resolve, reject) => {
    pendingNative.set(id, { resolve, reject })
    chrome.send(method, payload === undefined ? [id] : [id, payload])
  })
}

// --- Web Worker Bridge ---
let worker: Worker | null = null
let nextWorkerReqId = 1
const pendingWorker = new Map<
  number,
  { resolve: (value: any) => void; reject: (err: Error) => void }
>()

function getWorker(): Worker {
  if (!worker) {
    worker = new Worker('/recall_worker.bundle.js', { type: 'module' })
    worker.onmessage = (event: MessageEvent<any>) => {
      const { id, ok, result, error } = event.data
      const entry = pendingWorker.get(id)
      if (!entry) {
        return
      }
      pendingWorker.delete(id)
      if (ok) {
        entry.resolve(result)
      } else {
        entry.reject(new Error(String(error ?? 'Worker error')))
      }
    }
    worker.onerror = (err) => {
      pendingWorker.forEach((entry) => {
        entry.reject(new Error(err.message || 'Recall worker crashed'))
      })
      pendingWorker.clear()
      worker = null
    }
  }
  return worker
}

function callWorker<T>(payload: Record<string, unknown>): Promise<T> {
  const id = nextWorkerReqId++
  return new Promise<T>((resolve, reject) => {
    pendingWorker.set(id, { resolve, reject })
    getWorker().postMessage({ id, ...payload })
  })
}

// --- DOM Elements & State ---
const $ = <T extends HTMLElement>(id: string): T =>
  document.getElementById(id) as T

const queryInput = $<HTMLInputElement>('query')
const resultsList = $<HTMLUListElement>('results')
const listTitle = $<HTMLDivElement>('list-title')
const emptyBox = $<HTMLDivElement>('empty')
const statsLine = $<HTMLParagraphElement>('stats-line')
const detailStats = $<HTMLDivElement>('detail-stats')
const pauseBtn = $<HTMLButtonElement>('pause-btn')
const pausedBanner = $<HTMLDivElement>('paused-banner')
const modelBanner = $<HTMLDivElement>('model-banner')
const settingsToggle = $<HTMLButtonElement>('settings-toggle')
const settingsPanel = $<HTMLElement>('settings-panel')
const modelStatus = $<HTMLDivElement>('model-status')
const modelPill = $<HTMLSpanElement>('model-pill')
const downloadBox = $<HTMLDivElement>('download-box')
const downloadProgress = $<HTMLProgressElement>('download-progress')
const downloadDetail = $<HTMLDivElement>('download-detail')
const downloadBtn = $<HTMLButtonElement>('model-download-btn')
const cancelBtn = $<HTMLButtonElement>('model-cancel-btn')
const deleteBtn = $<HTMLButtonElement>('model-delete-btn')
const indexingBanner = $<HTMLDivElement>('indexing-banner')
const indexingLabel = $<HTMLSpanElement>('indexing-label')
const indexingPct = $<HTMLSpanElement>('indexing-pct')
const indexingProgress = $<HTMLProgressElement>('indexing-progress')
const optSaving = $<HTMLInputElement>('opt-saving')
const optAiOverview = $<HTMLInputElement>('opt-ai-overview')
const optRetention = $<HTMLSelectElement>('opt-retention')
const syncCard = $<HTMLDivElement>('sync-card')
const syncStatus = $<HTMLDivElement>('sync-status')
const excludedForm = $<HTMLFormElement>('excluded-form')
const excludedInput = $<HTMLInputElement>('excluded-input')
const excludedError = $<HTMLDivElement>('excluded-error')
const excludedEmpty = $<HTMLDivElement>('excluded-empty')
const excludedList = $<HTMLUListElement>('excluded-list')

let currentState: FullState | null = null
let currentPeriod: Period = 'all'
let searchGeneration = 0
let searchTimer: ReturnType<typeof setTimeout> | null = null
let indexingActive = false
let verifyingModel = false

function sinceMs(period: Period): number {
  const now = Date.now()
  if (period === 'today') {
    const d = new Date(now)
    d.setHours(0, 0, 0, 0)
    return d.getTime()
  }
  if (period === 'week') {
    return now - 7 * DAY_MS
  }
  if (period === 'month') {
    return now - 30 * DAY_MS
  }
  return 0
}

function formatDate(ms: number): string {
  const date = new Date(ms)
  const now = new Date()
  if (date.toDateString() === now.toDateString()) {
    return date.toLocaleTimeString(undefined, {
      hour: '2-digit',
      minute: '2-digit',
    })
  }
  const sameYear = date.getFullYear() === now.getFullYear()
  return date.toLocaleDateString(
    undefined,
    sameYear
      ? { day: 'numeric', month: 'short' }
      : { day: 'numeric', month: 'short', year: 'numeric' },
  )
}

function formatMb(bytes: number): string {
  return String(Math.round(bytes / (1024 * 1024)))
}

function renderState(state: FullState) {
  currentState = state
  const { settings, stats, modelFilesPresent, download } = state

  statsLine.textContent = isItalian
    ? `${stats.pages} pagine · ${stats.pages - stats.pending} indicizzate`
    : `${stats.pages} pages · ${stats.pages - stats.pending} indexed`
  detailStats.textContent = isItalian
    ? `${stats.pages} pagine salvate · ${stats.pending} in attesa · ${stats.chunks} blocchi vettoriali`
    : `${stats.pages} saved pages · ${stats.pending} pending · ${stats.chunks} vector chunks`

  pauseBtn.textContent = settings.paused
    ? t('pauseOffLabel')
    : t('pauseOnLabel')
  pauseBtn.classList.toggle('paused', settings.paused)
  pauseBtn.setAttribute('aria-pressed', String(!settings.paused))
  pausedBanner.hidden = !settings.paused
  modelBanner.hidden = settings.modelReady || download.state === 'downloading'

  optSaving.checked = !settings.paused
  optAiOverview.checked = settings.saveAiOverview
  optRetention.value = String(settings.retentionMonths)

  renderSync(state.sync)
  renderExcluded(settings.excludedSites)
  renderModelStatus(settings.modelReady, modelFilesPresent, download)
}

function renderModelStatus(
  modelReady: boolean,
  filesPresent: boolean,
  download: DownloadStatus,
) {
  if (download.state === 'downloading') {
    downloadBox.hidden = false
    downloadBtn.hidden = true
    cancelBtn.hidden = false
    deleteBtn.hidden = true
    modelPill.className = 'status-pill missing'
    modelPill.textContent = `${formatMb(download.downloadedBytes)} / ${MODEL_TOTAL_MB} MB`
    const ratio =
      download.totalBytes > 0
        ? Math.min(1, download.downloadedBytes / download.totalBytes)
        : 0
    downloadProgress.value = ratio
    downloadDetail.textContent = isItalian
      ? `Scaricamento modello locale: ${formatMb(download.downloadedBytes)} di ${formatMb(download.totalBytes)} MB`
      : `Downloading local model: ${formatMb(download.downloadedBytes)} of ${formatMb(download.totalBytes)} MB`
    modelStatus.textContent = downloadDetail.textContent
    return
  }

  downloadBox.hidden = true
  cancelBtn.hidden = true

  if (verifyingModel) {
    modelPill.className = 'status-pill missing'
    modelPill.textContent = '...'
    modelStatus.textContent = t('modelVerifying')
    downloadBtn.hidden = true
    deleteBtn.hidden = true
    return
  }

  if (modelReady && filesPresent) {
    modelPill.className = 'status-pill ready'
    modelPill.textContent = t('pillReady')
    modelStatus.textContent = t('modelReadyDesc')
    downloadBtn.hidden = true
    deleteBtn.hidden = false
  } else if (download.state === 'error') {
    modelPill.className = 'status-pill missing'
    modelPill.textContent = t('pillMissing')
    modelStatus.textContent = download.error || t('modelMissingDesc')
    downloadBtn.hidden = false
    deleteBtn.hidden = !filesPresent
  } else {
    modelPill.className = 'status-pill missing'
    modelPill.textContent = t('pillMissing')
    modelStatus.textContent = filesPresent
      ? t('modelVerifying')
      : t('modelMissingDesc')
    downloadBtn.hidden = false
    deleteBtn.hidden = !filesPresent
  }
}

function renderSync(sync?: SyncState) {
  syncCard.hidden = !sync
  if (!sync) {
    return
  }
  const messages = {
    unknown: 'syncUnknown',
    unavailable: 'syncUnavailable',
    disabled: 'syncDisabled',
    error: 'syncError',
    ok: 'syncOk',
  } as const
  const message = t(messages[sync.status])
  syncStatus.textContent =
    sync.status === 'ok'
      ? `${message} ${formatDate(sync.lastSyncedAt)}`
      : message
}

function renderExcluded(sites: string[]) {
  excludedList.replaceChildren()
  excludedEmpty.hidden = sites.length > 0
  for (const site of sites) {
    const li = document.createElement('li')
    const span = document.createElement('span')
    span.textContent = site
    const btn = document.createElement('button')
    btn.className = 'link-btn'
    btn.type = 'button'
    btn.textContent = t('reEnable')
    btn.onclick = async () => {
      await callNative('brave_recall.setSiteExcluded', {
        site,
        excluded: false,
      })
      await refreshState()
    }
    li.append(span, btn)
    excludedList.append(li)
  }
}

function renderHits(
  hits: SearchHit[],
  title: string,
  emptyText: string,
  query = '',
  isExcerpt = false,
) {
  resultsList.replaceChildren()
  listTitle.textContent = hits.length > 0 ? title : ''
  emptyBox.hidden = hits.length > 0
  emptyBox.textContent = emptyText

  for (const { page, snippet } of hits) {
    const li = document.createElement('li')
    li.className = 'hit'
    li.tabIndex = 0
    li.title = page.url
    const target = urlAtPassage(page.url, snippet, query, isExcerpt)

    const badge = document.createElement('div')
    badge.className = 'badge'
    badge.textContent = (page.site || page.host || '?').charAt(0)

    const body = document.createElement('div')
    body.className = 'hit-body'
    const name = document.createElement('div')
    name.className = 'hit-title'
    name.textContent = page.title || page.url
    const meta = document.createElement('div')
    meta.className = 'hit-meta'
    meta.textContent = `${page.site || page.host} · ${formatDate(page.lastVisitedAt)}`
    body.append(name, meta)

    if (snippet) {
      const snip = document.createElement('div')
      snip.className = 'hit-snippet'
      snip.textContent = snippet
      body.append(snip)
    }

    const actions = document.createElement('div')
    actions.className = 'hit-actions'

    const delBtn = document.createElement('button')
    delBtn.className = 'hit-action'
    delBtn.type = 'button'
    delBtn.textContent = '×'
    delBtn.title = t('deletePageTitle')
    delBtn.onclick = async (e) => {
      e.stopPropagation()
      await callNative('brave_recall.deletePage', { id: page.id })
      li.remove()
      await refreshState()
    }

    const site = page.site || page.host
    const banBtn = document.createElement('button')
    banBtn.className = 'hit-action'
    banBtn.type = 'button'
    banBtn.textContent = '⊘'
    banBtn.title = `${t('excludeSiteTitle')}: ${site}`
    banBtn.onclick = async (e) => {
      e.stopPropagation()
      const ok = confirm(
        isItalian
          ? `Escludere "${site}" ed eliminare le sue pagine da Recall?`
          : `Exclude "${site}" and remove its saved pages from Recall?`,
      )
      if (!ok) {
        return
      }
      await callNative('brave_recall.setSiteExcluded', {
        site,
        excluded: true,
      })
      await refreshState()
      await runSearch()
    }

    actions.append(delBtn, banBtn)
    li.append(badge, body, actions)
    li.onclick = () => {
      void callNative('brave_recall.openUrl', { url: target })
    }
    li.onkeydown = (e) => {
      if (e.key === 'Enter') {
        void callNative('brave_recall.openUrl', { url: target })
      }
    }
    resultsList.append(li)
  }
}

async function runSearch() {
  const query = queryInput.value.trim()
  const gen = ++searchGeneration
  if (!query) {
    const pages = await callNative<PageRecord[]>('brave_recall.recent', {
      limit: 50,
      fromMs: sinceMs(currentPeriod),
    })
    if (gen !== searchGeneration) {
      return
    }
    renderHits(
      pages.map((page) => ({ page, snippet: null, score: 1 })),
      t('recentTitle'),
      t('emptyHistory'),
    )
    return
  }

  listTitle.textContent = t('searching')
  const fromMs = sinceMs(currentPeriod)
  try {
    if (!currentState?.settings.modelReady) {
      const hits = await callNative<SearchHit[]>('brave_recall.searchKeyword', {
        query,
        fromMs,
        limit: RESULT_LIMIT,
      })
      if (gen !== searchGeneration) {
        return
      }
      renderHits(hits, t('resultsTitle'), t('noResults'), query, true)
      return
    }

    const queryVec = await callWorker<Float32Array>({
      type: 'embedQuery',
      query,
    })
    if (gen !== searchGeneration) {
      return
    }

    const data = await callNative<{
      named: PageRecord[]
      vectors: VectorEntry[]
    }>('brave_recall.getSearchCandidates', {
      query,
      fromMs,
      nameLimit: RESULT_LIMIT,
    })
    if (gen !== searchGeneration) {
      return
    }

    const now = Date.now()
    const bestByPage = new Map<
      number,
      { chunkId: number; lastVisitedAt: number; score: number }
    >()
    for (const v of data.vectors) {
      const rawBytes = base64ToBytes(v.vectorB64)
      if (rawBytes.length !== VECTOR_BYTES) {
        continue
      }
      const sim = dotEncoded(
        queryVec,
        new DataView(rawBytes.buffer, rawBytes.byteOffset, rawBytes.byteLength),
        0,
      )
      const prev = bestByPage.get(v.pageId)
      if (!prev || sim > prev.score) {
        bestByPage.set(v.pageId, {
          chunkId: v.chunkId,
          lastVisitedAt: v.lastVisitedAt,
          score: sim,
        })
      }
    }

    const ranked = Array.from(bestByPage.entries())
      .map(([pageId, item]) => {
        const ageDays = Math.max(0, (now - item.lastVisitedAt) / DAY_MS)
        const boost = RECENCY_WEIGHT * Math.exp(-ageDays / RECENCY_DAYS)
        return {
          pageId,
          chunkId: item.chunkId,
          score: item.score + boost,
        }
      })
      .filter((item) => item.score >= MIN_SCORE)
      .sort((a, b) => b.score - a.score)
      .slice(0, CANDIDATES)

    const seen = new Set(data.named.map((p) => p.id))
    const semanticToFetch = ranked
      .filter((r) => !seen.has(r.pageId))
      .slice(0, RESULT_LIMIT)
    // Pages found by name also open at their best passage, if they have one.
    const toResolve = [
      ...ranked.filter((r) => seen.has(r.pageId)),
      ...semanticToFetch,
    ]

    const resolved =
      toResolve.length > 0
        ? await callNative<Array<{ page: PageRecord; snippet: string }>>(
            'brave_recall.resolveChunks',
            {
              items: toResolve.map((r) => ({
                pageId: r.pageId,
                chunkId: r.chunkId,
              })),
            },
          )
        : []
    if (gen !== searchGeneration) {
      return
    }

    const resolvedMap = new Map<number, { page: PageRecord; snippet: string }>()
    for (const item of resolved) {
      resolvedMap.set(item.page.id, item)
    }

    const hits: SearchHit[] = []
    for (const page of data.named) {
      const snippet = resolvedMap.get(page.id)?.snippet ?? null
      hits.push({ page, snippet, score: 1 })
    }
    for (const r of semanticToFetch) {
      const hit = resolvedMap.get(r.pageId)
      if (hit) {
        hits.push({
          page: hit.page,
          snippet: hit.snippet,
          score: r.score,
        })
      }
    }
    renderHits(
      hits.slice(0, RESULT_LIMIT),
      t('resultsTitle'),
      t('noResults'),
      query,
    )
  } catch (error) {
    if (gen !== searchGeneration) {
      return
    }
    renderHits([], '', String(error))
  }
}

async function indexPendingPages() {
  if (indexingActive || !currentState?.settings.modelReady) {
    return
  }
  indexingActive = true
  try {
    const initialTotal = currentState.stats.pending
    let processed = 0
    while (currentState?.settings.modelReady) {
      const batch = await callNative<PendingPage[]>(
        'brave_recall.getPendingPages',
        { limit: 2 },
      )
      if (batch.length === 0) {
        break
      }
      indexingBanner.hidden = false
      for (const page of batch) {
        const chunks = chunkPage(page.text)
        const encodedChunks: Array<{ text: string; vectorB64: string }> = []
        for (let i = 0; i < chunks.length; i += INDEX_BATCH) {
          const slice = chunks.slice(i, i + INDEX_BATCH)
          const vectors = await callWorker<Uint8Array[]>({
            type: 'embedDocs',
            items: slice.map((text) => ({ title: page.title, text })),
          })
          for (let k = 0; k < slice.length; k++) {
            encodedChunks.push({
              text: slice[k],
              vectorB64: bytesToBase64(new Uint8Array(vectors[k])),
            })
          }
        }
        await callNative('brave_recall.replaceChunks', {
          pageId: page.id,
          textUpdatedAt: page.updatedAt,
          chunks: encodedChunks,
        })
        processed++
        const denom = Math.max(initialTotal, processed)
        indexingProgress.value = denom > 0 ? processed / denom : 1
        indexingLabel.textContent = isItalian
          ? `Indicizzazione semantica: ${processed} / ${denom}`
          : `Semantic indexing: ${processed} / ${denom}`
        indexingPct.textContent = `${Math.round((processed / denom) * 100)}%`
      }
      await refreshState(false)
    }
  } finally {
    indexingActive = false
    indexingBanner.hidden = true
    await refreshState(false)
  }
}

async function verifyAndEnableModel() {
  if (verifyingModel) {
    return
  }
  verifyingModel = true
  if (currentState) {
    renderState(currentState)
  }
  try {
    await callWorker({ type: 'verify' })
    await callNative('brave_recall.setModelVerified', { verified: true })
    await refreshState(false)
    void indexPendingPages()
    if (queryInput.value.trim()) {
      void runSearch()
    }
  } catch (error) {
    await callNative('brave_recall.setModelVerified', { verified: false })
    modelStatus.textContent = String(error)
  } finally {
    verifyingModel = false
    await refreshState(false)
  }
}

async function refreshState(triggerIndex = true) {
  const state = await callNative<FullState>('brave_recall.getState')
  renderState(state)
  if (
    state.modelFilesPresent
    && !state.settings.modelReady
    && state.download.state !== 'downloading'
    && !verifyingModel
  ) {
    void verifyAndEnableModel()
  } else if (
    triggerIndex
    && state.settings.modelReady
    && state.stats.pending > 0
    && !indexingActive
  ) {
    void indexPendingPages()
  }
}

// --- Event Bindings ---
queryInput.oninput = () => {
  if (searchTimer !== null) {
    clearTimeout(searchTimer)
  }
  searchTimer = setTimeout(() => {
    void runSearch()
  }, 250)
}

queryInput.onkeydown = (e) => {
  if (e.key === 'Enter') {
    if (searchTimer !== null) {
      clearTimeout(searchTimer)
    }
    void runSearch()
  }
}

document.querySelectorAll<HTMLButtonElement>('.chip').forEach((chip) => {
  chip.onclick = () => {
    currentPeriod = (chip.dataset.period as Period) || 'all'
    document.querySelectorAll('.chip').forEach((c) => {
      c.classList.toggle('selected', c === chip)
    })
    void runSearch()
  }
})

async function togglePaused() {
  if (!currentState) {
    return
  }
  await callNative('brave_recall.updateSettings', {
    paused: !currentState.settings.paused,
  })
  await refreshState(false)
}

pauseBtn.onclick = () => {
  void togglePaused()
}
$<HTMLButtonElement>('resume-btn').onclick = () => {
  void togglePaused()
}

function setSettingsOpen(open: boolean) {
  settingsPanel.hidden = !open
  settingsToggle.setAttribute('aria-expanded', String(open))
}

settingsToggle.onclick = () => setSettingsOpen(settingsPanel.hidden)
$<HTMLButtonElement>('settings-close').onclick = () => setSettingsOpen(false)
$<HTMLButtonElement>('open-model-settings').onclick = () =>
  setSettingsOpen(true)

downloadBtn.onclick = () => {
  void callNative('brave_recall.downloadModel')
}
cancelBtn.onclick = () => {
  void callNative('brave_recall.cancelModelDownload')
}
deleteBtn.onclick = async () => {
  const ok = confirm(
    isItalian
      ? 'Eliminare il modello AI locale (~329 MB)? La ricerca testuale continuerà a funzionare.'
      : 'Delete the local AI model (~329 MB)? Keyword search will keep working.',
  )
  if (!ok) {
    return
  }
  await callWorker({ type: 'release' }).catch(() => {})
  await callNative('brave_recall.deleteModel')
  await refreshState(false)
}

optSaving.onchange = () => {
  void callNative('brave_recall.updateSettings', {
    paused: !optSaving.checked,
  }).then(() => refreshState(false))
}

optAiOverview.onchange = () => {
  void callNative('brave_recall.updateSettings', {
    saveAiOverview: optAiOverview.checked,
  }).then(() => refreshState(false))
}

optRetention.onchange = () => {
  void callNative('brave_recall.updateSettings', {
    retentionMonths: Number(optRetention.value),
  }).then(() => refreshState(false))
}

excludedForm.onsubmit = async (e) => {
  e.preventDefault()
  const raw = excludedInput.value.trim()
  if (!raw || !raw.includes('.')) {
    excludedError.hidden = false
    excludedError.textContent = isItalian
      ? 'Inserisci un dominio valido (es. banca.it)'
      : 'Enter a valid domain (e.g. bank.com)'
    return
  }
  excludedError.hidden = true
  await callNative('brave_recall.setSiteExcluded', {
    site: raw,
    excluded: true,
  })
  excludedInput.value = ''
  await refreshState(false)
  await runSearch()
}

$<HTMLButtonElement>('index-now-btn').onclick = () => {
  void indexPendingPages()
}

$<HTMLButtonElement>('sync-btn').onclick = () => {
  void callNative('brave_recall.syncNow')
}

// Picks up what the Recall app saved from other browsers in the meantime.
document.addEventListener('visibilitychange', () => {
  if (document.visibilityState === 'visible') {
    void callNative('brave_recall.syncNow')
  }
})

$<HTMLButtonElement>('clear-all-btn').onclick = async () => {
  const ok = confirm(
    isItalian
      ? currentState?.sync?.status === 'ok'
        ? "Cancellare tutta la cronologia e gli indici salvati in Recall, qui e nell'app Recall?"
        : 'Cancellare tutta la cronologia e gli indici salvati in Recall?'
      : currentState?.sync?.status === 'ok'
        ? 'Delete all pages and embeddings stored in Recall, here and in the Recall app?'
        : 'Delete all pages and embeddings stored in Recall?',
  )
  if (!ok) {
    return
  }
  await callNative('brave_recall.clearAll')
  await refreshState(false)
  await runSearch()
}

eventListeners.add((event, data) => {
  if (event === 'downloadProgress' && currentState) {
    currentState.download = data
    renderModelStatus(
      currentState.settings.modelReady,
      currentState.modelFilesPresent,
      data,
    )
    return
  }
  if (event === 'downloadComplete') {
    void refreshState(false).then(() => verifyAndEnableModel())
    return
  }
  if (event === 'pagesChanged' || event === 'stateChanged') {
    void refreshState(true).then(() => {
      if (!queryInput.value.trim()) {
        void runSearch()
      }
    })
  }
})

document.addEventListener('DOMContentLoaded', () => {
  applyTranslations()
  void refreshState(true).then(() => runSearch())
  void callNative('brave_recall.syncNow')
})
