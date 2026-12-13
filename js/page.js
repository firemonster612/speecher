// Enhance the static downloads and run the sample dictations locally.
const get = document.querySelector('#get');
function suggestDownload(id, name) {
  const build = document.getElementById(id);
  get.href = build.href;
  get.querySelector('span').textContent = `Download for ${name}`;
  const requirement = document.querySelector('#requirement');
  requirement.textContent = build.querySelector('.requirement').textContent;
  if (id === 'mac' || id === 'windows') {
    requirement.after(' ', document.querySelector('.install-guide').cloneNode(true));
  }
}

async function matchPlatform() {
  const { userAgent, platform, maxTouchPoints, userAgentData } = navigator;
  if (/Android/.test(userAgent)) {
    suggestDownload('apk', 'Android');
  } else if (/iPhone|iPad|iPod|CrOS/.test(userAgent) || (/Mac/.test(platform) && maxTouchPoints > 1)) {
    return;
  } else if (/Mac/.test(platform)) {
    suggestDownload('mac', 'macOS');
  } else if (/Win/.test(platform)) {
    suggestDownload('windows', 'Windows');
  } else if (/Linux x86_64/.test(platform)) {
    // Chromium can report Linux x86_64 on ARM devices.
    if (userAgentData?.getHighEntropyValues) {
      const hints = await userAgentData.getHighEntropyValues(['architecture', 'bitness']);
      if (hints.architecture !== 'x86' || hints.bitness !== '64') return;
    }
    suggestDownload('linux', 'Linux');
  }
}
matchPlatform().catch(error => console.warn('Could not suggest a download', error));

// Each clip has a printed sleeve, a waveform and word timings in seconds.
const player = document.querySelector('.player');
const demo = player.querySelector('#demo');
const tracks = player.querySelectorAll('.tracks button');
const covers = player.querySelectorAll('.sleeve img');
const progress = player.querySelector('#progress rect');
const result = player.querySelector('#result');
const listen = document.querySelector('.hero .listen');
let audio;
let words;
let starts;
let frame;

function drawWave() {
  const fraction = audio.currentTime / audio.duration || 0;
  progress.setAttribute('width', 528 * fraction);
  const index = starts.findLastIndex(time => time <= audio.currentTime);
  words.forEach((word, i) => word.classList.toggle('spoken', i === index));
  if (!audio.paused) frame = requestAnimationFrame(drawWave);
}

function syncPlayer() {
  cancelAnimationFrame(frame);
  player.classList.toggle('playing', !audio.paused);
  demo.setAttribute('aria-label', audio.paused ? 'Play sample' : 'Pause sample');
  drawWave();
}

function selectSample(button) {
  if (audio) {
    audio.pause();
    audio.currentTime = 0;
  }
  for (const [index, track] of tracks.entries()) {
    const sample = document.getElementById(track.getAttribute('aria-controls'));
    const selected = track === button;
    track.setAttribute('aria-pressed', String(selected));
    sample.hidden = covers[index].hidden = !selected;
  }
  const sample = player.querySelector('.sample:not([hidden])');
  audio = sample.querySelector('audio');
  words = sample.querySelectorAll('.words span');
  starts = sample.dataset.starts.split(' ').map(Number);
  player.querySelector('#bars').setAttribute('d', sample.dataset.wave);
  player.querySelector('.time').textContent = sample.dataset.time;
  result.className = 'sr';
  result.textContent = '';
  syncPlayer();
}

async function playSample() {
  commitAudio.pause();
  result.className = 'sr';
  result.textContent = '';
  try {
    await audio.play();
  } catch (error) {
    if (error.name === 'AbortError') return;
    result.className = 'error';
    result.textContent = 'Audio unavailable. The example is shown above.';
    syncPlayer();
  }
}

for (const clip of player.querySelectorAll('audio')) {
  for (const event of ['playing', 'pause', 'ended']) {
    clip.addEventListener(event, () => {
      if (clip !== audio) return;
      syncPlayer();
      if (event === 'ended') result.textContent = clip.parentElement.querySelector('strong').innerText;
    });
  }
}
for (const track of tracks) {
  track.addEventListener('click', () => {
    if (track.getAttribute('aria-pressed') === 'true') return;
    selectSample(track);
    result.textContent = audio.parentElement.innerText;
  });
}
selectSample(tracks[0]);
listen.hidden = player.querySelector('.tracks').hidden = player.querySelector('.transport').hidden = false;
demo.addEventListener('click', () => audio.paused ? playSample() : audio.pause());
listen.addEventListener('click', () => {
  const view = player.offsetHeight <= window.innerHeight ? player : player.querySelector('.player-body');
  view.scrollIntoView({ block: 'center' });
  demo.focus({ preventScroll: true });
  playSample();
});

// The presets illustrate independent model choices in a desktop writing profile.
const presets = document.querySelector('.presets');
const speechModel = document.querySelector('#speech-model');
const cleanupModel = document.querySelector('#cleanup-model');

function updateMix() {
  document.querySelector('#hears').textContent = speechModel.value;
  document.querySelector('#writes').textContent = cleanupModel.value;
  for (const preset of presets.querySelectorAll('button')) {
    const matches = preset.dataset.speech === speechModel.value && preset.dataset.cleanup === cleanupModel.value;
    preset.setAttribute('aria-pressed', String(matches));
  }
  for (const select of [speechModel, cleanupModel]) {
    const channel = select.closest('.channel');
    channel.style.setProperty('--angle', (select.selectedIndex - 1) * 28 + 'deg');
  }
}

for (const preset of presets.querySelectorAll('button')) {
  preset.addEventListener('click', () => {
    speechModel.value = preset.dataset.speech;
    cleanupModel.value = preset.dataset.cleanup;
    updateMix();
  });
}
speechModel.addEventListener('change', updateMix);
cleanupModel.addEventListener('change', updateMix);
presets.hidden = speechModel.disabled = cleanupModel.disabled = false;
updateMix();

// A prerecorded example only. No shell, microphone or network access.
const commitAudio = document.querySelector('#commit-audio');
const commitPlay = document.querySelector('#commit-play');
const commitResult = document.querySelector('#commit-result');
const commitMessage = commitResult.textContent;
commitPlay.hidden = false;
commitPlay.addEventListener('click', async () => {
  if (!commitAudio.paused) return commitAudio.pause();
  audio.pause();
  try {
    await commitAudio.play();
  } catch (error) {
    if (error.name !== 'AbortError') commitResult.textContent = 'Audio unavailable. ' + commitMessage;
  }
});
function updateCommit() {
  const playing = !commitAudio.paused;
  commitPlay.querySelector('span').textContent = playing ? 'Pause example' : 'Play example';
  commitPlay.classList.toggle('playing', playing);
  commitResult.textContent = playing ? 'Listening…' : commitMessage;
}
commitAudio.addEventListener('playing', updateCommit);
commitAudio.addEventListener('pause', updateCommit);

const review = document.querySelector('#review');
const draft = document.querySelector('#draft');
const original = draft.querySelector('mark');
const instruction = document.querySelector('#instruction');
const cue = instruction.querySelector('span');
const firstCue = cue.textContent;
const decisions = review.querySelector('.decisions');
const accept = document.querySelector('#accept');
const reset = document.querySelector('#reset');
const editStatus = document.querySelector('#edit-status');

review.hidden = false;
instruction.addEventListener('click', () => {
  const followUp = !decisions.hidden;
  const change = document.querySelector(followUp ? '#later' : '#shorter');
  const comparison = document.createElement('span');
  comparison.className = 'sr';
  comparison.textContent = `Original: ${original.textContent} Proposed edit: `;
  draft.replaceChildren(comparison, change.content.cloneNode(true));
  if (followUp) {
    instruction.hidden = true;
    accept.focus({ preventScroll: true });
  } else {
    cue.textContent = 'Try “Change the deadline to noon on Friday”';
    decisions.hidden = false;
  }
  review.scrollIntoView({ block: 'nearest' });
});

function finishEdit(keep) {
  if (keep) {
    draft.querySelectorAll('del, .sr').forEach(word => word.remove());
    draft.querySelectorAll('ins').forEach(word => word.replaceWith(word.textContent));
  } else {
    draft.textContent = original.textContent;
  }
  editStatus.textContent = keep ? 'Edit accepted.' : 'Original kept.';
  decisions.hidden = instruction.hidden = true;
  reset.hidden = false;
  reset.focus({ preventScroll: true });
}

accept.addEventListener('click', () => finishEdit(true));
document.querySelector('#discard').addEventListener('click', () => finishEdit(false));
reset.addEventListener('click', () => {
  draft.replaceChildren(original);
  editStatus.textContent = '';
  reset.hidden = true;
  cue.textContent = firstCue;
  instruction.hidden = false;
  instruction.focus({ preventScroll: true });
});

// Each example has a shareable link. Without JavaScript, the links jump
// to the same sections in a single document.
const extras = document.querySelector('#examples');
const guide = document.querySelector('.guide');
const examples = [...guide.querySelectorAll('section')];
const links = guide.querySelectorAll('nav a');

function showExample(active) {
  for (const example of examples) example.hidden = example !== active;
  for (const link of links) {
    if (link.hash === '#' + active.id) link.setAttribute('aria-current', 'location');
    else link.removeAttribute('aria-current');
  }
}

function linkedExample() {
  return examples.find(section => location.hash === '#' + section.id);
}

function followLink() {
  const target = linkedExample();
  const destination = document.getElementById(location.hash.slice(1));
  if (!location.hash || destination === extras) showExample(examples[0]);
  if (target) {
    extras.open = true;
    showExample(target);
    target.querySelector('h2').focus({ preventScroll: true });
    guide.scrollIntoView();
  } else if (destination?.matches('.extras')) {
    destination.open = true;
    destination.scrollIntoView();
  }
}

showExample(examples[0]);
window.addEventListener('hashchange', followLink);
document.querySelector('a[href="#examples"]').addEventListener('click', () => {
  extras.open = true;
});
followLink();
