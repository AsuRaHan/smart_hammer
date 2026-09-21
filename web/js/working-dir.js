// working-dir.js — переключение рабочей директории агента через UI.
//
// Фронтенд не может менять CWD процесса напрямую → шлём запрос на бэкенд
// (POST /api/working-directory), который вызывает WorkingDirectory::Set.
//
// UI: поле ввода + кнопка «Переключить» + индикатор текущего CWD.
import { WD_INPUT, WD_GO, WD_HINT } from './store.js';
import { api } from './utils.js';

export function setWorkingDir(path) {
    WD_INPUT.value = path;
}

export function showWorkingDir(cwd) {
    WD_INPUT.value = cwd;
    WD_HINT.textContent = 'Текущая рабочая директория.';
    WD_GO.disabled = false;
}

export async function setWorkingDirUI() {
    const raw = WD_INPUT.value.trim();
    if (!raw) return;

    WD_GO.disabled = true;
    WD_GO.classList.add('wd-panel__go--busy');
    const svg = WD_GO.querySelector('svg');
    if (svg) svg.style.display = 'none';
    // appendChild (not textContent) so the <svg> stays in the DOM for cleanup.
    WD_GO.appendChild(document.createTextNode('…'));

    try {
        const data = await api('POST', '/api/working-directory', { path: raw });

        if (data && data.ok) {
            showWorkingDir(data.cwd);
        } else {
            // Неизвестный/недоступный путь. Показываем строку ошибки в подсказке
            // и не трогаем индикатор текущего CWD.
            WD_HINT.textContent = typeof data === 'string'
                ? data
                : data?.error
                    ? `Не удалось переключить: ${data.error}`
                    : 'Не удалось переключить рабочую директорию.';
        }
    } catch (e) {
        WD_HINT.textContent = `Ошибка: ${e.message}`;
    } finally {
        WD_GO.disabled = false;
        WD_GO.classList.remove('wd-panel__go--busy');
        if (svg) svg.style.display = '';
        // Убираем индикатор загрузки, не удаляя <svg>.
        while (WD_GO.lastChild && WD_GO.lastChild.nodeType === Node.TEXT_NODE)
            WD_GO.removeChild(WD_GO.lastChild);
    }
}

WD_GO.addEventListener('click', setWorkingDirUI);
// Enter в поле — тоже переключает.
WD_INPUT.addEventListener('keydown', e => {
    if (e.key === 'Enter') {
        e.preventDefault();
        setWorkingDirUI();
    }
});
