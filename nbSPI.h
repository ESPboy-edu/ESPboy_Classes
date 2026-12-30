/*
    Xtensa LX106 Micro-Optimized Interrupt-based HSPI Driver for ESP8266
    --------------------------------------------------------------------
    - 4-word register-batched 64-byte FIFO burst (__restrict__, compact 16-bit l32i.n/s32i.n)
    - Write-only SPI1S & SPI1CMD strobes in ISR hot path (no APB peripheral status reads)
    - Single branch (rem < 64) + tail-called cold path (keeps hot ISR leaf/frameless)
    - Unified 32-bit aligned state struct (single l32r base load, no uint16_t extui masking)
    - Half-duplex MOSI retention for zero-FIFO-write solid color fills
    - Automatic SPI1CLK & SPI1U restoration after the final bit leaves MOSI
*/


/*
    nbSPI.h - Non-Blocking Interrupt-Driven HSPI Driver for ESP8266 (LX106)
    -----------------------------------------------------------------------
    Streams pixel buffers to ST7735 / SPI TFT displays asynchronously in
    64-byte hardware FIFO bursts (GPIO13 MOSI, GPIO14 SCLK), freeing the CPU
    to render the next strip or run logic while HSPI transmits in background.

    Configuration (optional, define before #include "nbSPI.h"):
      #define NBSPI_40MHZ    0   // 1 = 40 MHz pixel bursts (panel/wiring
                                 // dependent), 0 = keep current SPI1CLK
      #define NBSPI_TDBG_IO  2   // Optional GPIO (0..15) timing debug pulse

    API:
      nbSPI_writeBytes(data, size)      Async send 'size' bytes from DRAM
      nbSPI_fillColor565(rgb565, px)    Async solid RGB565 fill (auto-swapped,
                                        single FIFO load with no ISR rewrites)
      nbSPI_fill16_raw(raw16, count)    Async fill with wire-order 16-bit word
      nbSPI_isBusy()                    True while data is still in flight
      nbSPI_waitDone()                  Wait for completion & register restore

    Quick Usage (with TFT_eSPI):
      NBSPI_ALIGN4 static uint16_t buf[2][128 * 16]; // Ping-pong DRAM buffers

      tft.startWrite();
      tft.setAddrWindow(0, 0, 128, 128);
      nbSPI_writeBytes(buf[0], sizeof(buf[0]));
      // ... render buf[1] or run non-SPI CPU work while buf[0] streams ...
      nbSPI_waitDone(); // Required before changing CS/DC or endWrite()
      tft.endWrite();

    Hardware & Integration Rules:
      1. Alignment & Memory: 'data' must reside in internal DRAM (not PROGMEM/
         Flash) on a 4-byte boundary (use NBSPI_ALIGN4 or heap/TFT_eSprite).
         Sizes not divisible by 4 read up to 3 padding bytes in the last word.
      2. Buffer Lifetime: Do not modify an active buffer until nbSPI_isBusy()
         is false (use two ping-pong buffers to overlap rendering and I/O).
      3. Byte Order: ST7735 expects big-endian RGB565 ((c >> 8) | (c << 8)).
         16-bit TFT_eSprite buffers match wire order by default.
      4. Bus Framing: Keep CS LOW and DC HIGH during background transfers.
         Call nbSPI_waitDone() before setAddrWindow(), endWrite(), or using
         other HSPI devices. Include nbSPI.h in a single .ino/.cpp unit.
*/


#pragma once
#include <Arduino.h>
#include <SPI.h>

// 1 = передача данных на 40 МГц (80 МГц / 2) с автовозвратом исходного SPI1CLK по завершении
// 0 = работа на текущей частоте шины (обычно 26.67 МГц в TFT_eSPI)
#ifndef NBSPI_40MHZ
#define NBSPI_40MHZ 0
#endif

// Выравнивание буферов в DRAM по границе 4 байт (обязательно для 32-битного чтения l32i)
#ifndef NBSPI_ALIGN4
#define NBSPI_ALIGN4 __attribute__((aligned(4)))
#endif

#ifdef NBSPI_TDBG_IO
    #if NBSPI_TDBG_IO < 16
        #define NBSPI_TDBG_HIGH (GPOS = (1U << NBSPI_TDBG_IO))
        #define NBSPI_TDBG_LOW  (GPOC = (1U << NBSPI_TDBG_IO))
    #else
        #error "Use IO 0-15!"
    #endif
#else
    #define NBSPI_TDBG_HIGH ((void)0)
    #define NBSPI_TDBG_LOW  ((void)0)
#endif

typedef struct __attribute__((aligned(4))) {
    uint32_t          rem;        // Остаток байт для загрузки в FIFO
    const uint32_t   *data;       // Текущий указатель в DRAM (nullptr = режим заливки)
    volatile uint32_t busy;       // 1 пока идёт передача (до ухода последнего бита с линии)
    uint32_t          saved_u;    // Исходное значение SPI1U (возврат MISO/DUPLEX)
#if NBSPI_40MHZ
    uint32_t          saved_clk;  // Исходный делитель SPI1CLK
#endif
    uint32_t          attached;   // Флаг однократной привязки вектора в ETS ROM
} nbSPI_State;

static nbSPI_State _nbspi = {
    0U, nullptr, 0U, 0U,
#if NBSPI_40MHZ
    0U,
#endif
    0U
};

// Проверка занятости без чтения регистров по медленной шине APB (1 чтение из DRAM)
static inline __attribute__((always_inline)) bool nbSPI_isBusy() {
    return _nbspi.busy != 0U;
}

// Ожидание полного завершения фоновой отправки и восстановления регистров SPI1
static inline __attribute__((always_inline)) void nbSPI_waitDone() {
    while (nbSPI_isBusy()) {}
}

#pragma GCC push_options
#pragma GCC optimize ("O2")

// Пакетное копирование 64 байт четвёрками слов:
// - 4 скретч-регистра (не вытесняет callee-saved a12..a15 в стек)
// - между l32i.n и s32i.n стоят 3 независимые инструкции (без Load-Use простоев конвейера)
// - смещения 0..60 байт кодируются короткими 16-битными инструкциями l32i.n / s32i.n
static inline __attribute__((always_inline))
void _nbSPI_copy64(uint32_t * __restrict__ fifo, const uint32_t * __restrict__ src) {
    uint32_t w0 = src[0],  w1 = src[1],  w2 = src[2],  w3 = src[3];
    fifo[0]  = w0;         fifo[1]  = w1; fifo[2]  = w2; fifo[3]  = w3;

    w0 = src[4];           w1 = src[5];  w2 = src[6];  w3 = src[7];
    fifo[4]  = w0;         fifo[5]  = w1; fifo[6]  = w2; fifo[7]  = w3;

    w0 = src[8];           w1 = src[9];  w2 = src[10]; w3 = src[11];
    fifo[8]  = w0;         fifo[9]  = w1; fifo[10] = w2; fifo[11] = w3;

    w0 = src[12];          w1 = src[13]; w2 = src[14]; w3 = src[15];
    fifo[12] = w0;         fifo[13] = w1; fifo[14] = w2; fifo[15] = w3;
}

// Холодный путь ISR: вызывается максимум 1–2 раза за весь буфер (неполный хвост и завершение)
static __attribute__((noinline)) IRAM_ATTR
void _nbSPI_coldISR(nbSPI_State *st, uint32_t rem) {
    if (rem != 0U) {
        // Отправка последнего неполного блока (1..63 байта)
        SPI1S = SPISTRIE;
        st->rem = 0U;

        const uint32_t mask = ~((uint32_t)SPIMMOSI << SPILMOSI);
        SPI1U1 = (SPI1U1 & mask) | (((rem << 3) - 1U) << SPILMOSI);

        const uint32_t * __restrict__ src = st->data;
        if (src != nullptr) {
            uint32_t * __restrict__ fifo = (uint32_t *)&SPI1W0;
            uint32_t words = (rem + 3U) >> 2;
            do {
                *fifo++ = *src++;
            } while (--words);
            st->data = nullptr;
        }

        asm volatile("" ::: "memory");
        SPI1CMD = SPIBUSY;
    } else {
        // Финальное прерывание: последний бит уже ушёл с линии MOSI
        SPI1S = 0U;
        ETS_SPI_INTR_DISABLE();
#if NBSPI_40MHZ
        SPI1CLK = st->saved_clk;
#endif
        SPI1U = st->saved_u;
        asm volatile("" ::: "memory");
        st->busy = 0U;
    }
    NBSPI_TDBG_LOW;
}

// Обработчик прерывания HSPI: горячий путь не создаёт стекового кадра и не читает регистры SPI1
static IRAM_ATTR void nbSPI_ISR(void *arg) {
    (void)arg;
    NBSPI_TDBG_HIGH;
    uint32_t ir = SPIIR;

    if (__builtin_expect((ir & (1U << SPII0)) != 0U, 0)) {
        SPI0S &= ~0x1FU;
    }

    if (__builtin_expect((ir & (1U << SPII1)) != 0U, 1)) {
        nbSPI_State * const st = &_nbspi;
        uint32_t rem = st->rem;

        // Единственная проверка длины в горячем пути; холодная ветка уходит в tail-call (j)
        if (__builtin_expect(rem < 64U, 0)) {
            _nbSPI_coldISR(st, rem);
            return;
        }

        SPI1S = SPISTRIE; // Сброс флагов статуса прямой записью без чтения APB
        st->rem = rem - 64U;

        const uint32_t * __restrict__ src = st->data;
        if (__builtin_expect(src != nullptr, 1)) {
            _nbSPI_copy64((uint32_t *)&SPI1W0, src);
            st->data = src + 16;
        }

        asm volatile("" ::: "memory");
        SPI1CMD = SPIBUSY;
    }
    NBSPI_TDBG_LOW;
}

static inline __attribute__((always_inline))
void _nbSPI_prepareBus(nbSPI_State *st) {
    uint32_t u = SPI1U;
    st->saved_u = u;
    // Отключаем MISO и дуплекс: аппаратура не перезаписывает SPI1W0..15 входным мусором с линии MISO
    SPI1U = u & ~((uint32_t)(SPIUMISO | SPIUDUPLEX));

#if NBSPI_40MHZ
    st->saved_clk = SPI1CLK;
    SPI1CLK = 0x00001001U; // 40 МГц (PRE=0, N=1, H=0, L=1)
#endif

    SPI0S &= ~0x1FU;
    SPI1S = SPISTRIE; // Очистка старых флагов после синхронных команд TFT_eSPI + включение TRANS_DONE
}

static inline __attribute__((always_inline))
void _nbSPI_kickBus(nbSPI_State *st) {
    if (__builtin_expect(st->attached == 0U, 0)) {
        ETS_SPI_INTR_ATTACH(nbSPI_ISR, NULL);
        st->attached = 1U;
    }
    ETS_SPI_INTR_ENABLE();
    asm volatile("" ::: "memory");
    SPI1CMD = SPIBUSY;
}

// Неблокирующая отправка буфера из DRAM (адрес data должен быть выровнен по 4 байтам)
static __attribute__((unused)) IRAM_ATTR
void nbSPI_writeBytes(const void *data, uint32_t size) {
    if (__builtin_expect(size == 0U, 0)) return;

    nbSPI_State * const st = &_nbspi;
    while (__builtin_expect(st->busy != 0U, 0)) {}

    NBSPI_TDBG_HIGH;
    st->busy = 1U;
    _nbSPI_prepareBus(st);

    const uint32_t * __restrict__ src = (const uint32_t *)data;
    uint32_t * __restrict__ fifo = (uint32_t *)&SPI1W0;
    const uint32_t mask = ~((uint32_t)SPIMMOSI << SPILMOSI);

    if (__builtin_expect(size >= 64U, 1)) {
        st->rem = size - 64U;
        st->data = src + 16;
        SPI1U1 = (SPI1U1 & mask) | (511U << SPILMOSI);
        _nbSPI_copy64(fifo, src);
    } else {
        st->rem = 0U;
        st->data = nullptr;
        SPI1U1 = (SPI1U1 & mask) | (((size << 3) - 1U) << SPILMOSI);
        uint32_t words = (size + 3U) >> 2;
        do {
            *fifo++ = *src++;
        } while (--words);
    }

    _nbSPI_kickBus(st);
    NBSPI_TDBG_LOW;
}

// Неблокирующая заливка экрана/окна 16-битным паттерном без перезаписи FIFO в прерываниях
// raw16 передаётся в том же порядке байт, в котором пиксели лежат в RAM-буфере
static __attribute__((unused)) IRAM_ATTR
void nbSPI_fill16_raw(uint16_t raw16, uint32_t count) {
    uint32_t size = count << 1;
    if (__builtin_expect(size == 0U, 0)) return;

    nbSPI_State * const st = &_nbspi;
    while (__builtin_expect(st->busy != 0U, 0)) {}

    NBSPI_TDBG_HIGH;
    st->busy = 1U;
    st->data = nullptr; // Сигнал для ISR: данные в SPI1W0..15 уже готовы, шину APB трогать не нужно
    _nbSPI_prepareBus(st);

    const uint32_t pattern = (uint32_t)raw16 | ((uint32_t)raw16 << 16);
    uint32_t * __restrict__ fifo = (uint32_t *)&SPI1W0;
    fifo[0]  = pattern; fifo[1]  = pattern; fifo[2]  = pattern; fifo[3]  = pattern;
    fifo[4]  = pattern; fifo[5]  = pattern; fifo[6]  = pattern; fifo[7]  = pattern;
    fifo[8]  = pattern; fifo[9]  = pattern; fifo[10] = pattern; fifo[11] = pattern;
    fifo[12] = pattern; fifo[13] = pattern; fifo[14] = pattern; fifo[15] = pattern;

    const uint32_t mask = ~((uint32_t)SPIMMOSI << SPILMOSI);
    if (__builtin_expect(size >= 64U, 1)) {
        st->rem = size - 64U;
        SPI1U1 = (SPI1U1 & mask) | (511U << SPILMOSI);
    } else {
        st->rem = 0U;
        SPI1U1 = (SPI1U1 & mask) | (((size << 3) - 1U) << SPILMOSI);
    }

    _nbSPI_kickBus(st);
    NBSPI_TDBG_LOW;
}

#pragma GCC pop_options

// Удобная обёртка заливки стандартным цветом RGB565 (например TFT_BLACK, TFT_RED, 0xF800)
// Автоматически переставляет старший и младший байты под порядок бит ST7735
static inline __attribute__((always_inline))
void nbSPI_fillColor565(uint16_t rgb565, uint32_t pixels) {
    uint16_t swapped = (uint16_t)((rgb565 >> 8) | (rgb565 << 8));
    nbSPI_fill16_raw(swapped, pixels);
}