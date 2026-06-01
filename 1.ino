#include <SPI.h>
#include <lvgl.h>
#include <TFT_eSPI.h>
#include <XPT2046_Touchscreen.h> 
#include <Preferences.h> 
#include <VescUart.h>            

// Подключаем автосгенерированный интерфейс из вашего репозитория
#include "ui.h"

// --- НАСТРОЙКИ ПИНОВ ПЛАТЫ CYD ---
#define XPT2046_IRQ 36
#define XPT2046_MOSI 32
#define XPT2046_MISO 39
#define XPT2046_CLK  25
#define XPT2046_CS   33
#define LCD_BACK_LIGHT_PIN 21

// МЕНЯЕМ ПИНЫ UART ДЛЯ VESC (Используем гарантированно свободные пины ESP32)
// Если провода припаяны к 27 и 22, оставьте их, но если данные не пойдут - перекиньте на 16 и 17.
#define VESC_RX 27  
#define VESC_TX 22  

static const uint32_t screenWidth  = 320;
static const uint32_t screenHeight = 240;

TFT_eSPI tft = TFT_eSPI();
XPT2046_Touchscreen ts(XPT2046_CS, XPT2046_IRQ); 

Preferences prefs; 
VescUart vesc; 

// Буферы отрисовки LVGL
static lv_disp_draw_buf_t draw_buf;
static lv_color_t buf[screenWidth * 10];

// Телеметрия
int brightnessPct = 75;   
int batteryS = 13;        
float polePairs = 15.0;       
float wheelDiameterInches = 10.0; 
float wheelDiameter = 0.254;      
float battMinVoltage = 41.0;
float battMaxVoltage = 54.6;

float speed = 0.0;
float voltage = 53.2;
int battPercent = 0;

unsigned long lastVescUpdate = 0;
const unsigned long vescInterval = 100; // Опрос VESC 10 раз в секунду

// Драйвер дисплея
void my_disp_flush(lv_disp_drv_t *disp, const lv_area_t *area, lv_color_t *color_p) {
    uint32_t w = (area->x2 - area->x1 + 1);
    uint32_t h = (area->y2 - area->y1 + 1);
    tft.startWrite();
    tft.setAddrWindow(area->x1, area->y1, w, h);
    tft.pushColors((uint16_t *)&color_p->full, w * h, true);
    tft.endWrite();
    lv_disp_flush_ready(disp);
}

// Драйвер тачскрина
void my_touchpad_read(lv_indev_drv_t *indev_driver, lv_indev_data_t *data) {
    if (ts.touched()) {
        TS_Point p = ts.getPoint();
        int touchX = map(p.x, 3900, 240, 0, screenWidth); 
        int touchY = map(p.y, 240, 3900, 0, screenHeight); 
        data->point.x = constrain(touchX, 0, screenWidth);
        data->point.y = constrain(touchY, 0, screenHeight);
        data->state = LV_INDEV_STATE_PR;   
    } else {
        data->state = LV_INDEV_STATE_REL;  
    }
}

// --- ПРАВИЛЬНАЯ ФУНКЦИЯ ОБНОВЛЕНИЯ ДАННЫХ ИНТЕРФЕЙСА ---
void updateUiData() {
    // 1. Расчет и обновление процентов батареи
    battPercent = (voltage - battMinVoltage) / (battMaxVoltage - battMinVoltage) * 100.0;
    battPercent = constrain(battPercent, 0, 100);

    // Дуга батареи
    if(ui_Slider_Battery != NULL) {
        lv_slider_set_value(ui_Slider_Battery, battPercent, LV_ANIM_OFF);
    }
    // Цифры заряда батареи
    if(ui_Label_Battery_Number != NULL) {
        lv_label_set_text_fmt(ui_Label_Battery_Number, "%d", battPercent);
    }

    // 2. Обновление дуги скорости
    if(ui_Slider_Speed != NULL) {
        lv_slider_set_value(ui_Slider_Speed, (int)speed, LV_ANIM_OFF);
    }
    
    // 3. Вывод цифр скорости (Строго по вашей рабочей иерархии объектов)
    char speedStr[10];
    sprintf(speedStr, "%d", (int)speed);

    // Главные крупные цифры по центру
    if(ui_Speed_Number_1 != NULL) {
        lv_label_set_text(ui_Speed_Number_1, speedStr);
    }
    
    // Вторые цифры скорости (если используются в проекте)
    if(ui_Speed_Number_2 != NULL) {
        lv_label_set_text(ui_Speed_Number_2, speedStr);
    }
}

void setup() {
    Serial.begin(115200);
    delay(500);
    Serial.println("[INIT] Запуск системы...");
    
    // Инициализация UART2 для связи с VESC
    Serial2.begin(115200, SERIAL_8N1, VESC_RX, VESC_TX);
    vesc.setSerialPort(&Serial2);

    // Инициализация экрана
    tft.begin();
    tft.setRotation(3); 
    tft.invertDisplay(true);

    pinMode(LCD_BACK_LIGHT_PIN, OUTPUT);
    analogWrite(LCD_BACK_LIGHT_PIN, map(brightnessPct, 0, 100, 0, 255));

    // Инициализация тачскрина
    SPI.begin(XPT2046_CLK, XPT2046_MISO, XPT2046_MOSI, XPT2046_CS);
    ts.begin();
    ts.setRotation(3);

    // Инициализация LVGL
    lv_init();
    lv_disp_draw_buf_init(&draw_buf, buf, NULL, screenWidth * 10);

    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = screenWidth;
    disp_drv.ver_res = screenHeight;
    disp_drv.flush_cb = my_disp_flush; 
    disp_drv.draw_buf = &draw_buf;
    lv_disp_drv_register(&disp_drv);

    static lv_indev_drv_t indev_drv;
    lv_indev_drv_init(&indev_drv);
    indev_drv.type = LV_INDEV_TYPE_POINTER;
    indev_drv.read_cb = my_touchpad_read; 
    lv_indev_drv_register(&indev_drv);

    // Запуск проекта SquareLine Studio
    ui_init(); 

    // БЛОКИРУЕМ ручное перетаскивание слайдеров пальцами, 
    // чтобы они управлялись ТОЛЬКО программно от VESC
    if(ui_Slider_Speed != NULL) {
        lv_obj_clear_flag(ui_Slider_Speed, LV_OBJ_FLAG_CLICKABLE);
    }
    if(ui_Slider_Battery != NULL) {
        lv_obj_clear_flag(ui_Slider_Battery, LV_OBJ_FLAG_CLICKABLE);
    }

    Serial.println("[INIT] Экран готов. Ожидание пакетов VESC...");
}

void loop() {
    // Тики времени для LVGL анимаций
    static unsigned long lastTick = 0;
    if (millis() - lastTick >= 5) {
        lv_tick_inc(millis() - lastTick);
        lastTick = millis();
    }

    // Обработчик графического движка
    lv_timer_handler(); 

    // Опрос VESC
    if (millis() - lastVescUpdate >= vescInterval) {
        lastVescUpdate = millis();

        // Запрашиваем телеметрию
        if (vesc.getVescValues()) {
            Serial.println("[UART] Данные с VESC успешно получены!");
            voltage = vesc.data.inpVoltage;
            float erpm = vesc.data.rpm; 
            
            wheelDiameter = wheelDiameterInches * 0.0254; 
            float wheelCircumference = wheelDiameter * 3.14159;
            
            if (abs(erpm) > 50) { 
                speed = (abs(erpm) / polePairs) * 60.0 * wheelCircumference / 1000.0;
            } else {
                speed = 0.0;
            }
        } 
        else {
            // Если функция вернула false — выводим ошибку в монитор порта
            Serial.println("[UART ERROR] Ошибка чтения кадра VESC. Проверьте подключение.");
            
            // Очищаем буфер от битых байт
            while (Serial2.available() > 0) {
                Serial2.read();
            }
        }

        // Обновляем экран актуальными переменными
        updateUiData();
    }
    delay(2);
}