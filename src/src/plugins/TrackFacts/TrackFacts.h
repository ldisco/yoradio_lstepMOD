// TrackFacts.h - Плагин для отображения интересных фактов о песнях
// v0.4.1 - iTunes по умолчанию (2); слот 4 — Groq (ранее MusicBrainz)
// Потолок итераций — TRACKFACTS_MAX_PER_TRACK; сохранённый лимит — TRACKFACTS_CONFIG_COUNT_MAX (myoptions.h).
#ifndef TrackFacts_H
#define TrackFacts_H

#include "../../pluginsManager/pluginsManager.h"
#include <Arduino.h>
#include <LittleFS.h>
#include <vector>
#include <freertos/semphr.h>   // [v0.3.23] Мьютекс для защиты потоков
#include "../../../myoptions.h" // [v0.3.23] myoptions (в т.ч. TRACKFACTS_*_PROXY)
#include "TrackFactsProxy.h"    // effective proxy URL + флаги UI

// [v0.4.0] Подключаем базовый интерфейс провайдеров
#include "providers/FactProvider.h"

// Источники данных для получения фактов
enum class FactSource {
  GEMINI = 0,       // Google Gemini Flash (бесплатный уровень)
  DEEPSEEK = 1,     // DeepSeek AI
  ITUNES = 2,       // iTunes Search API (бесплатно, по умолчанию)
  LASTFM = 3,       // База Last.fm (нужен ключ)
  GROQ = 4,         // Groq LLM (нужен ключ; значение 4 совместимо с сохранённым trackFactsProvider)
  CUSTOM = 5
};

// Выбор языка для генерации факта
enum class FactLanguage {
  RUSSIAN = 0,
  ENGLISH = 1,
  AUTO = 2
};

class TrackFacts : public Plugin {
public:
  TrackFacts();
  void on_ticker() override;           // Вызывается каждую секунду из основного цикла
  void on_track_change() override;     // Вызывается при смене трека плеером (по метаданным)
  void on_station_change() override;   // Вызывается при смене станции (next/prev/выбор в списке)
  void on_setup() override;            // Инициализация при старте системы

  // Методы для изменения конфигурации извне (например, из web-сервера)
  void setFactSource(FactSource source);
  void setProvider(uint8_t provider);  // Установка провайдера по индексу из веб-морды
  /** Перечитать API-ключи всех провайдеров из config.store. */
  void reloadApiKeys();
  void setLanguage(FactLanguage lang);
  void setFactCount(uint8_t count);    // Настройка количества фактов на один трек (1-5)
  void setEnabled(bool enabled);
  bool requestManualFact(String* rejectReason = nullptr); // Ручной запрос факта из WebUI (true = запрос поставлен в очередь)
  bool isRequestPending() const { return manualRequestPending || isRequestInProgress; }
  /**
   * Для WebUI ⏳: не держим «ожидание» на старом треке.
   * Если FactsTask ещё жив (TLS), но epoch уже сменился (трек другой) — для UI запрос сброшен.
   * CoverDL по-прежнему смотрит isRequestPending()/isRequestActive() и ждёт реальный конец TLS.
   */
  bool isRequestPendingForUi() const;
  /** true — для текущего трека ещё ожидаются доп. факты (серия N>1 у Gemini/DeepSeek/Groq); для /api/current-fact и WebUI. */
  bool isMultiFactGatherOngoing();
  
  // Система уведомлений (Toast) в WebUI через WebSocket.
  // sendStatus только кладёт JSON в слот; в сокет шлёт NetServer::loop().
  void sendStatus(const char* msg, bool isError = false);
  // Забрать отложенный toast. Вызывать только из NetServer::loop().
  static bool takePendingWebToast(char* out, size_t outSize);

  // Методы для получения текущих настроек
  bool isEnabled() const { return _enabled; }
  FactLanguage getLanguage() const { return currentLanguage; }
  uint8_t getFactsCount() const { return factsPerTrack; }
  bool isRequestActive() const { return isRequestInProgress; }  // активен ли FactsTask (SSL); changeMode больше не ждёт
  /**
   * Сброс при смене WEB/SD/BT: инвалидировать летящий SSL (epoch++), обнулить очереди/UI.
   * Не форсим isRequestInProgress=false — FactsTask сама снимет флаг после stale epoch
   * (иначе CoverDL мог стартовать TLS параллельно с ещё живым handshake).
   */
  void abortForModeSwitch();
  /** Строка «исполнитель — трек» без рекламных хвостов (*** www.…) для /api/current-fact и диалога. */
  String currentFactTrackLabelForApi() const;
  /** true — lastTitle уже совпал с live metaTitle (можно подменять title в API лейблом плагина). */
  bool factLabelSyncedWithMeta(const String& liveMetaTitle) const;
  /** Ручной запрос «ещё фрагмент» при уже показанных фактах — для подписи «дозагружаем…» только в этом случае. */
  bool manualMoreFragmentsUi() const;
  /**
   * Для WebUI: AI-серия (facts per track > 1) не завершена, в RAM уже есть факты, можно запросить следующий тапом.
   * Не true при пустом списке (первый фрагмент — ветка «пустой ответ») и не во время уже идущего запроса.
   */
  bool incompleteIterativeSeriesForApi() const;
  /** Для /api/current-fact: дисклеймер «текст от ИИ» в WebUI только при реальном ответе LLM (не iTunes/Last.fm и не запасной iTunes). */
  bool factsContentFromAi() const { return _displayFactsAreAi; }

private:
  String lastTitle;       // Оригинальный заголовок для отслеживания смены трека
  String lastArtist;      // Распарсенное имя исполнителя
  String lastParsedTitle; // Распарсенное название песни
  std::vector<String> currentFacts;    // Вектор накопленных фактов для текущего трека
  SemaphoreHandle_t _factsMutex;       // [v0.3.23] Мьютекс для безопасного доступа к текущим фактам
  uint8_t currentFactIndex;
  uint32_t factLoadTime;  // Время последнего запроса (для таймеров задержки)
  uint32_t lastTickerCheck;
  bool factLoaded;        // Флаг, что все факты для трека загружены (кэш или API)
  bool isRequestInProgress; // Флаг активного HTTP-запроса
  /** epoch на момент старта текущего FactsTask — для UI: после смены трека ⏳ гасим сразу. */
  uint32_t _activeRequestEpoch;
  bool _enabled;

  // Параметры для задачи FreeRTOS (сетевые запросы в отдельном потоке)
  struct TaskParams {
      String artist;
      String title;
      TrackFacts* instance;
      /** Снимок _factsSslEpoch на момент fetchFact; при смене станции/трека эпоха растёт — результат отбрасываем. */
      uint32_t sslEpoch;
      /** Для итеративных AI: номер запроса 1..N и краткий список уже выданных фактов. */
      uint8_t factIndex1;
      uint8_t factTotal;
      String priorFactsBrief;
      bool isManual;
  };
  static void fetchTask(void* parameter);

  FactSource currentSource;           // Провайдер, выбранный пользователем
  FactSource _effectiveSource;        // Реально используемый провайдер (может отличаться при failover)
  FactLanguage currentLanguage;
  // API-ключи по индексу FactSource (Gemini=0, DeepSeek=1, LastFM=3, Groq=4).
  String _apiKeys[6];
  const String& apiKeyFor(FactSource src) const;
  uint8_t factsPerTrack;              // Сколько всего фактов нужно собрать для одного трека
  uint16_t factRequestCounter;
  uint32_t trackChangeMs;        // Время начала текущего трека
  bool autoRequestDone;          // Был ли выполнен авто-запрос для трека
  bool manualRequestPending;     // Ожидается ручной запрос
  uint32_t manualRequestAtMs;    // Когда можно делать ручной запрос
  uint32_t manualRequestDeadlineMs; // До какого момента ручной запрос может ждать условий, иначе отменяем с ошибкой
  uint32_t manualStableSinceMs;     // С какого времени поток считается непрерывно стабильным для low-buffer manual retry
  /** Установлен в on_ticker перед fetchFact: true = ручной запрос (не подменять AI→iTunes на FLAC). */
  bool _pendingFetchIsManual;
  /** Пользователь запросил следующий фрагмент, когда в RAM уже есть хотя бы один факт. */
  bool _manualMoreFragmentsUi;
  /** Увеличивается при смене станции/трека; не сбрасывать isRequestInProgress там — иначе CoverDL параллелит TLS с FactsTask → -32512. */
  uint32_t _factsSslEpoch;
  bool _displayFactsAreAi;

  // === Failover (Отказоустойчивость) ===
  // Если пользователь выбрал провайдера, требующего ключ, но ключ не задан,
  // система переключается на iTunes и уведомляет пользователя.
  bool _failoverActive;               // Флаг: работает ли failover (переключено на iTunes)
  bool _failoverNotified;             // Флаг: уведомление уже показано пользователю (показываем 1 раз)
  uint32_t _suppressFailoverToastUntilMs; // Не показывать тост «нет ключа» до этого времени (ввод ключа в настройках)
  void checkFailover();               // Проверка необходимости failover перед каждым запросом

  // [v0.4.1] Массив провайдеров — создаются в конструкторе, индексированы по FactSource
  FactProvider* _providers[6];         // Gemini=0, DeepSeek=1, iTunes=2, LastFM=3, Groq=4, Custom=5
  FactProvider* getProvider(FactSource src); // Получить провайдер по FactSource
  void syncProviderSettings();         // Синхронизировать API ключ и язык со всеми провайдерами

  uint32_t lastStatusMs;               // Время последней отправки статуса (анти-спам)
  /** Один toast за трек: факт фактически пришёл с iTunes после сбоя AI. */
  bool _notifiedItunesAiFallback;
  /** Один toast за трек: авто-запрос на FLAC принудительно через iTunes. */
  bool _notifiedFlacItunesAuto;
  /** Один toast за трек: «факт не получен» — только диалог, не строка currentFact/meta. */
  bool _notifiedFactExhaustedToast;
  /**
   * Анти-спам I2: ручной запрос после отказа FactsTask «приоритет звуку» возвращаем в очередь
   * не более одного раза на нажатие (раньше — бесконечно, с новым дедлайном +90 с каждый раз).
   */
  bool _manualRequeueUsed;
  /** Анти-спам I2: дедлайн ручного запроса продлеваем не более одного раза на нажатие. */
  bool _manualDeadlineExtended;
  /** Анти-спам I2: авто-запрос — toast «мало памяти» из on_ticker не чаще одного раза за трек. */
  bool _notifiedHeapDeferToast;
  /** Сброс ручной очереди с одним toast (для отказов, которые сами не пройдут: память / HTTPS-поток). */
  void dropManualRequestWithToast(const char* msg, bool isError);

  // === Файловый кэш (File-based Cache) ===
  // Каждый трек хранится в отдельном .txt файле в папке /data/facts/
  // Имя файла — DJB2 хэш от нормализованного ключа "artist|title"
  // Индексный файл index.txt отслеживает все файлы для LRU-ротации
  static constexpr const char* FACTS_CACHE_DIR  = "/data/facts";
  static constexpr const char* FACTS_INDEX_PATH = "/data/facts/index.txt";
#ifdef FACTS_CACHE_MAX_BYTES
  static constexpr size_t FACTS_CACHE_MAX_BYTES_LIMIT = (size_t)FACTS_CACHE_MAX_BYTES;
#else
  static constexpr size_t FACTS_CACHE_MAX_BYTES_LIMIT = 1 * 1024 * 1024; // 1 МБ лимит на папку
#endif

  // DJB2 хэш для генерации имени файла (аналогично coverHash из config.cpp)
  static uint32_t djb2Hash(const String& str);

  // Генерация полного пути к файлу кэша: /data/facts/<hash>.txt
  String factsCachePath(const String& trackKey);

  // Генерация нормализованного ключа трека: "artist|title" в нижнем регистре
  String generateTrackKey(const String& artist, const String& title);

  // Создание папки кэша, если она не существует
  void ensureFactsDir();

  // Чтение фактов из файлового кэша (возвращает true если найдены)
  // Читает файл "на лету", не загружая весь кэш в RAM
  bool getFactsFromCache(const String& trackKey, std::vector<String>& facts);

  // Сохранение нового факта в файловый кэш (дописывает строку в файл трека)
  // Дубликаты отсекаются; в кэш-файле — литерал 10 строк (не TRACKFACTS_MAX_PER_TRACK /
  // TRACKFACTS_CONFIG_COUNT_MAX).
  void saveFactToCache(const String& trackKey, const String& fact);

  // Регистрация файла в индексе + ротация LRU при превышении лимита 1 МБ
  void registerFactsCacheFile(const String& path);

  // Обновляет глобальную переменную ::currentFact для отображения в WebUI и на экране
  void updateDisplayFact(const String& fact);

  // Определяет, нужно ли кэшировать факт от данного провайдера
  // Кэшируем только "дорогие" факты от AI (Gemini, DeepSeek)
  bool shouldCacheFact(FactSource source) const;

  // [v0.4.0] Основной метод запроса — делегирует провайдеру через FactProvider
  void fetchFact(const String& artist, const String& title);

  // Обновляет окно "стабильного потока" для ручного low-buffer запроса.
  // Логика: если поток WEB играет, буфер >= порога и есть регулярная активность, накапливаем время стабильности.
  // Если любое условие нарушено — окно стабильности сбрасывается.
  void updateManualStabilityWindow(uint32_t now);

  // Проверка, можно ли запускать ручной запрос в режиме low-buffer retry.
  // true, если буфер >= MANUAL_FACTS_MIN_BUFFER_PERCENT и поток стабилен
  // непрерывно MANUAL_FACTS_STABLE_WINDOW_MS (оба — options.h / myoptions.h).
  // При rejectReason != nullptr заполняет человекочитаемую причину отказа для toast в WebUI.
  bool canRunManualLowBufferRetry(uint32_t now, String* rejectReason = nullptr) const;

  // Служебные методы
  void processMetadata();
  String getLanguageCode();
};

#endif
