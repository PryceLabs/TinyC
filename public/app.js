const button = document.querySelector('button');
const output = document.querySelector('pre');
async function refresh() {
  button.disabled = true;
  try {
    const response = await fetch('/api/status', {cache: 'no-store'});
    if (!response.ok) throw new Error();
    output.textContent = JSON.stringify(await response.json(), null, 2);
  } catch {
    output.textContent = 'Status unavailable. Try again.';
  } finally {
    button.disabled = false;
  }
}
button.onclick = refresh;
refresh();
