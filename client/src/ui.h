#pragma once
// Небольшие помощники интерфейса: тёмная тема (палитра), UTF-8 → SFML,
// надписи, панели, бейджи, поле ввода, строка статуса. Только примитивы,
// без игровой логики.
#include <SFML/Graphics.hpp>
#include <string>

#include "sfml_compat.h"

namespace client::ui {

// ---------- Палитра тёмной темы ----------
// (sf::Color в SFML 2.5 не constexpr — потому обычные inline-константы.)
inline const sf::Color kBg{16, 19, 28};            // фон окна
inline const sf::Color kPanelBg{24, 28, 42, 242};  // фон панелей
inline const sf::Color kPanelBorder{62, 72, 102};  // рамка панелей
inline const sf::Color kAccent{96, 180, 255};      // акцент: выбор, ссылки
inline const sf::Color kText{235, 238, 247};       // основной текст
inline const sf::Color kTextDim{150, 157, 178};    // второстепенный текст
inline const sf::Color kGood{104, 208, 128};       // успех / гонка
inline const sf::Color kWarn{244, 176, 78};        // ожидание / отсчёт
inline const sf::Color kGold{255, 214, 90};        // победа / призёры

// ---------- Текст ----------
// Перевод UTF-8 строки в sf::String (SFML внутри ждёт UTF-32).
sf::String utf8(const std::string& s);

// Надпись с заданными шрифтом/размером/цветом/позицией.
sf::Text label(const sf::Font& font, const std::string& s, unsigned size,
               const sf::Color& color, float x, float y,
               sf::Text::Style style = sf::Text::Regular);

// Надпись, центрированная по X в диапазоне [x0, x0+w].
sf::Text labelCentered(sf::RenderTarget& rt, const sf::Font& font,
                       const std::string& s, unsigned size, const sf::Color& color,
                       float x0, float w, float y,
                       sf::Text::Style style = sf::Text::Regular);

// ---------- Панели ----------
// Скруглённый прямоугольник (веер треугольников по контуру с дугами):
// одна геометрия — ровная полупрозрачность без наложений. borderT > 0 —
// рамка толщиной borderT цветом border.
void drawRoundRect(sf::RenderTarget& rt, float x, float y, float w, float h,
                   float radius, const sf::Color& fill,
                   const sf::Color& border = sf::Color::Transparent,
                   float borderT = 0);

// Панель: скруглённый фон с рамкой, заголовок с акцентной чертой под ним.
void drawPanel(sf::RenderTarget& rt, const sf::Font& font, float x, float y,
               float w, float h, const std::string& title);

// Горизонтальная линия-разделитель.
void drawHLine(sf::RenderTarget& rt, float x, float y, float w,
               sf::Color color = kPanelBorder);

// Бейдж: цветная точка + короткая подпись (состояния, счётчики).
void drawBadge(sf::RenderTarget& rt, const sf::Font& font, float x, float y,
               const sf::Color& color, const std::string& text);

// Подсказка-«чип»: скруглённая пилюля с клавишей + пояснение.
// Возвращает ширину (зазор включён) для последовательной раскладки.
float drawKeyHint(sf::RenderTarget& rt, const sf::Font& font, float x, float y,
                  const std::string& key, const std::string& desc);

// ---------- Ввод ----------
// Однострочный редактор текста: TextEntered/Backspace, лимит байтов.
struct TextInput {
  std::string text;      // UTF-8
  bool active = false;   // активен ли ввод
  size_t maxBytes = 64;  // лимит длины в байтах

  void handleEvent(const sf::Event& e);
};

// Строка статуса внизу окна (ошибки — красным).
void drawStatusBar(sf::RenderTarget& rt, const sf::Font& font,
                   const std::string& text, bool isError,
                   float windowW, float windowH);

// ---------- Форматирование ----------
// Формат времени раунда: миллисекунды → «M:СС.дд».
std::string formatTime(uint32_t ms);

// Обрезка длинного текста по границе UTF-8 с многоточием.
std::string clip(const std::string& s, size_t maxBytes);

} // namespace client::ui
