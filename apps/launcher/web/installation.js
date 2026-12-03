/* Horizontal installation uses the existing fields, handlers and backend status. */
(() => {
  const get = id => document.getElementById(id);
  const install = get('install');
  const pages = ['Arquivos do jogo', 'Preparar jogo', 'Conteúdo adicional'];
  install.classList.add('installation-wizard');
  const root = document.createElement('div'); root.id = 'install-flow';
  i18n.html(root, `<div class="flow-shell">
    <nav class="flow-steps" aria-label="Etapas da instalação">${pages.map((label, i) => `<button type="button" id="flow-step-${i}" data-flow-step="${i}" aria-controls="flow-panel-${i}" ${i === 2 ? 'disabled' : ''}><b aria-hidden="true"></b><span>${label}<small></small></span></button>`).join('')}</nav>
    <div class="flow-window"><div class="flow-track">${pages.map((label, i) => `<section class="flow-page" id="flow-panel-${i}" aria-labelledby="flow-heading-${i}"><header class="flow-page-head"><h2 tabindex="-1" id="flow-heading-${i}">${label}</h2></header></section>`).join('')}</div></div>
    <footer class="flow-footer"><button type="button" class="ghost" id="flow-back">← Voltar</button><p id="flow-guidance" role="status"></p><button type="button" class="primary" id="flow-next">Preparar jogo</button></footer>
  </div>`);
  install.append(root);
  get('flow-panel-0').append(get('step-files'));
  const tools = get('prepare-tools');
  get('flow-panel-1').append(tools, get('step-build'));
  const addons = get('flow-panel-2');
  const nav = document.createElement('nav'); nav.className = 'flow-addon-tabs';
  nav.setAttribute('aria-label', 'Conteúdo adicional');
  i18n.html(nav, '<button type="button" data-install-addon="dlc" aria-controls="dlc-card">Booster Course Pass</button><button type="button" data-install-addon="ctgp" aria-controls="ctgp-card">CTGP Deluxe</button><button type="button" data-install-addon="mods" aria-controls="play-mods" hidden>Mods RomFS</button>');
  const dlc = get('dlc-card'), dlcSelect = get('dlc-enabled');
  const dlcSettingsHeader = dlcSelect.parentElement;
  addons.append(nav, dlc);
  const ctgp = get('ctgp-card');
  const ctgpHome = document.createComment('CTGP settings location'); ctgp.before(ctgpHome);
  const playAddons = get('play-content-panel'), mods = get('play-mods');
  let step = 0, addon = 'dlc', playAddon = 'dlc', status = null, initial = true;
  let files = false, done = false;
  const access = [true, true, false];
  const playContentOpen = () => !get('play').hidden && !playAddons.hidden;
  function mountAddon() {
    const onPlay = playContentOpen();
    const onInstall = !install.hidden;
    const home = onPlay ? playAddons : addons;
    const selected = onPlay ? playAddon : addon;
    if (nav.parentElement !== home) home.prepend(nav, dlc);
    const dlcHeader = onPlay ? get('dlc-title').parentElement : dlcSettingsHeader;
    if (dlcSelect.parentElement !== dlcHeader) {
      dlcHeader.append(dlcSelect);
      dlcSelect.setAttribute('aria-describedby', onPlay ? 'dlc-hint' : 'settings-dlc-hint');
    }
    if (onPlay || onInstall) {
      if (ctgp.parentElement !== home) home.append(ctgp);
      ctgp.hidden = selected !== 'ctgp';
    } else if (ctgp.parentElement === addons || ctgp.parentElement === playAddons) {
      ctgpHome.after(ctgp);
      window.dispatchEvent(new Event('contentmounted'));
    }
    dlc.hidden = selected !== 'dlc';
    mods.hidden = selected !== 'mods';
    for (const button of nav.querySelectorAll('button')) {
      button.hidden = button.dataset.installAddon === 'mods' && !onPlay;
      button.setAttribute('aria-pressed', String(button.dataset.installAddon === selected));
    }
  }
  function draw() {
    root.querySelector('.flow-track').style.transform = `translateX(-${step * 100}%)`;
    const complete = [files, done, false];
    for (let i = 0; i < pages.length; i++) {
      const button = get(`flow-step-${i}`), page = get(`flow-panel-${i}`);
      button.disabled = !access[i]; button.classList.toggle('completed', complete[i]);
      if (i === step) button.setAttribute('aria-current', 'step'); else button.removeAttribute('aria-current');
      button.querySelector('b').textContent = complete[i] ? '✓' : i + 1;
      i18n.text(button.querySelector('small'), complete[i] ? 'Concluído' : i === 2 ? 'Opcional' : '');
      page.inert = i !== step; page.setAttribute('aria-hidden', String(i !== step));
    }
    get('flow-back').disabled = step === 0;
    const next = get('flow-next');
    next.hidden = step === 1;
    next.disabled = step === 0 && !done && get('build').disabled;
    i18n.text(next, done ? 'Ir para Jogar →' : 'Preparar jogo');
    i18n.text(get('flow-guidance'), step === 2 ? 'DLC e CTGP são opcionais. Você pode adicioná-los depois.'
      : !files && !done ? 'Selecione base, atualização 4.0.1 e chaves, ou uma pasta extraída válida.'
      : '');
    mountAddon();
  }
  function go(next, focus = true) {
    if (!access[next]) return;
    step = next; draw();
    if (focus) {
      get(`flow-heading-${step}`).focus({preventScroll: true});
      const button = get(`flow-step-${step}`), nav = root.querySelector('.flow-steps');
      nav.scrollTo({left: button.offsetLeft - nav.offsetLeft, behavior: 'auto'});
    }
  }
  get('flow-back').onclick = () => go(access.slice(0, step).lastIndexOf(true));
  get('flow-next').onclick = () => done ? showTab('play') : get('build').click();
  root.querySelector('.flow-steps').onclick = event => { const button = event.target.closest('[data-flow-step]'); if (button) go(Number(button.dataset.flowStep)); };
  root.querySelector('.flow-steps').onkeydown = event => {
    if (!['ArrowLeft', 'ArrowRight', 'Home', 'End'].includes(event.key)) return;
    event.preventDefault();
    const next = event.key === 'Home' ? 0 : event.key === 'End' ? access.lastIndexOf(true) : step + (event.key === 'ArrowRight' ? 1 : -1);
    go(next); get(`flow-step-${step}`).focus({preventScroll: true});
  };
  let touch = null;
  const viewport = root.querySelector('.flow-window');
  viewport.addEventListener('touchstart', event => { if (!event.target.closest('input, select, textarea, button')) touch = [event.touches[0].clientX, event.touches[0].clientY]; }, {passive: true});
  viewport.addEventListener('touchend', event => {
    if (!touch) return;
    const dx = event.changedTouches[0].clientX - touch[0], dy = event.changedTouches[0].clientY - touch[1]; touch = null;
    if (Math.abs(dx) > 65 && Math.abs(dx) > Math.abs(dy) * 1.5) go(step + (dx < 0 ? 1 : -1));
  }, {passive: true});
  let lastWheel = 0, wasPreparing = false, lastSetupState;
  viewport.addEventListener('wheel', event => {
    if (Math.abs(event.deltaX) < 20 || Math.abs(event.deltaX) <= Math.abs(event.deltaY)) return;
    event.preventDefault();
    if (Date.now() - lastWheel > 500) { lastWheel = Date.now(); go(step + (event.deltaX > 0 ? 1 : -1)); }
  }, {passive: false});
  nav.onclick = event => {
    const button = event.target.closest('[data-install-addon]');
    if (!button) return;
    if (playContentOpen()) playAddon = button.dataset.installAddon;
    else addon = button.dataset.installAddon;
    mountAddon();
  };
  function updateStatus() {
    if (!status) return;
    files = gameFilesReady(status);
    const existing = !!(status.candidate || status.installed);
    const setupState = status.setup.state;
    const preparingTools = setupState === 'running';
    const setupInterrupted = ['failed', 'cancelled'].includes(setupState);
    const preparing = preparingTools || get('step-build').dataset.state === 'running';
    done = get('step-build').dataset.state === 'done';
    access[2] = done;
    if (setupState !== lastSetupState) {
      if (preparingTools || setupInterrupted) tools.open = true;
      else if (lastSetupState === 'running' && setupState === 'done') tools.open = false;
      lastSetupState = setupState;
    }
    if ((preparing && !wasPreparing) || (initial && (existing || setupInterrupted
        || ['failed', 'cancelled'].includes(status.build.state)))) step = 1;
    initial = false;
    wasPreparing = preparing;
    if (!access[step]) step = 1;
    get('build').disabled = get('build').dataset.busy === 'true' || !files;
    draw();
  }
  window.addEventListener('installationstatus', event => { status = event.detail; updateStatus(); });
  window.addEventListener('installationfileschange', updateStatus);
  window.addEventListener('installationpreparing', () => go(1));
  window.addEventListener('launchertabchange', () => mountAddon());
  window.addEventListener('playsectionchange', mountAddon);
  window.addEventListener('languagechange', draw);
  // Preserve existing shortcuts while opening the relevant horizontal page.
  document.addEventListener('click', event => {
    if (event.target.closest('[data-goto="install"]:not(#play-prepare)')) go(2, false);
  });
  draw();
})();
