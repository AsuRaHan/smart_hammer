// smooth-details.js — плавное раскрытие/схлопывание для <details>.
// Родной toggle у details мгновенный, поэтому держим details.open = true
// всегда, а визуальное состояние — через класс .collapsed.

export function bindSmoothDetails(details, { collapsed = true } = {}) {
    if (!details || details.dataset.smooth === '1') return;
    details.dataset.smooth = '1';

    // Всегда "открыт" для DOM — рендером управляем классом.
    details.open = true;

    const summary = details.querySelector('summary');
    if (!summary) return;

    if (collapsed) details.classList.add('collapsed');
    syncInert(details);

    const toggle = () => {
        details.classList.toggle('collapsed');
        syncInert(details);
    };

    summary.addEventListener('click', e => {
        e.preventDefault();
        toggle();
    });
    summary.addEventListener('keydown', e => {
        if (e.key === ' ' || e.key === 'Enter') {
            e.preventDefault();
            toggle();
        }
    });
}

// Пока свёрнуто — выключаем контент из tab-навигации и screen-reader'ов.
function syncInert(details) {
    const inner = details.querySelector('.details-inner');
    if (!inner) return;
    if (details.classList.contains('collapsed')) inner.setAttribute('inert', '');
    else                                        inner.removeAttribute('inert');
}

// Развернуть (для стрима, если хочется показывать «мысли» вживую).
export function expand(details) {
    if (!details) return;
    details.classList.remove('collapsed');
    syncInert(details);
}

// Свернуть.
export function collapse(details) {
    if (!details) return;
    details.classList.add('collapsed');
    syncInert(details);
}