# Сайт PGL Launcher

Статический лендинг без сборщика и зависимостей.

- Открыть локально: `site/index.html` в браузере.
- Кнопка **Скачать** ведёт на <https://github.com/sarsembekowa245-star/pgl/releases/tag/download>.
- Иконки лежат в `site/assets/` (`pgl.svg`, `pgl.png`).

## Публикация на GitHub Pages

В репозитории есть workflow `.github/workflows/pages.yml`, который публикует папку `site/`.

1. Открой **Settings → Pages**.
2. В поле **Source** выбери **GitHub Actions**.
3. Запушь изменения в `main` или запусти workflow вручную.

Адрес сайта появится в настройках Pages и в выводе шага `deploy`.
