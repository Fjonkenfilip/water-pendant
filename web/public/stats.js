const form = document.querySelector('#access')
const button = form.querySelector('button')
const key = document.querySelector('#key')
const status = document.querySelector('#status')
const panel = document.querySelector('#stats')
const dateFormat = new Intl.DateTimeFormat('sv-SE', {
  weekday: 'short', day: 'numeric', month: 'numeric', timeZone: 'UTC',
})

form.addEventListener('submit', async (event) => {
  event.preventDefault()
  panel.hidden = true
  button.disabled = true
  status.textContent = 'Hämtar statistik …'
  try {
    const response = await fetch('/api/water', {
      headers: { Authorization: `Bearer ${key.value.trim()}` },
    })
    if (response.status === 401) {
      status.textContent = 'Kontrollera läsnyckeln.'
      return
    }
    if (!response.ok) throw new Error('Request failed')
    showStats(await response.json())
    status.textContent = ''
    panel.hidden = false
  } catch {
    status.textContent = 'Statistiken kunde inte hämtas. Försök igen.'
  } finally {
    button.disabled = false
  }
})

function showStats({ days, undated }) {
  document.querySelector('#today').textContent = `${days.at(-1).liters} l`
  document.querySelector('#total').textContent = `${days.reduce((sum, day) => sum + day.liters, 0)} l`
  const undatedLabel = document.querySelector('#undated')
  undatedLabel.hidden = undated === 0
  undatedLabel.textContent = `${undated} l utan datum`

  const max = Math.max(1, ...days.map((day) => day.liters))
  const rows = days.map(({ date, liters }) => {
    const row = document.createElement('li')
    const label = document.createElement('time')
    label.dateTime = date
    label.textContent = dateFormat.format(new Date(date))
    const track = document.createElement('span')
    track.className = 'track'
    track.setAttribute('aria-hidden', 'true')
    const bar = document.createElement('span')
    bar.className = 'bar'
    bar.style.width = `${100 * liters / max}%`
    track.append(bar)
    const amount = document.createElement('strong')
    amount.textContent = `${liters} l`
    row.append(label, track, amount)
    return row
  })
  document.querySelector('#days').replaceChildren(...rows)
}
