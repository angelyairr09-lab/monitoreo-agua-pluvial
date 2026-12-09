#include <WiFi.h>
#include <PubSubClient.h>

// -------------------- WiFi --------------------
const char* ssid = "Mi Internet";
const char* password = "TU_CONTRASEÑA";

// -------------------- MQTT --------------------
const char* mqtt_server = "192.168.1.129";   // IP de tu servidor / Linux VM
const int mqtt_port = 1883;
const char* mqtt_topic = "pluvial/monitoreo";

// -------------------- Pines de Sensores --------------------
const int pinPH      = 36; // Pin VP (GPIO 36) - Salida analógica Po del PH014
const int pinTrigger = 5;  // Pin D5 (GPIO 5)   - Trigger JSN-SR04T
const int pinEcho    = 18; // Pin D18 (GPIO 18) - Echo JSN-SR04T (con divisor de voltaje)

// -------------------- Dimensiones del Tanque (80 Litros) --------------------
const float LARGO_CM                 = 85.0;
const float ANCHO_CM                 = 54.0;
const float ALTO_MAX_AGUA_CM         = 29.0;
const float CAPACIDAD_MAX_L          = 80.0;
const float DISTANCIA_SENSOR_FONDO_CM = 45.0; // Ajustar según altura real de montaje

// -------------------- Parámetros de Potabilidad y Calibración --------------------
const float PH_MIN_POTABLE = 6.5;
const float PH_MAX_POTABLE = 8.5;
float offset_pH = 0.00; // Calibrar con solución buffer pH 7.0
float Vcc = 3.3;

// -------------------- MQTT Client --------------------
WiFiClient espClient;
PubSubClient client(espClient);

// -------------------- Variables --------------------
unsigned long lastMsg = 0;
int idMuestra = 0;

// -------------------- Función para evaluar potabilidad --------------------
String obtenerEstadoAgua(float ph, float litros) {
  if (litros < 2.0) {
    return "SIN_MUESTRA";
  } else if (ph >= PH_MIN_POTABLE && ph <= PH_MAX_POTABLE) {
    return "POTABLE";
  } else if (ph < PH_MIN_POTABLE) {
    return "NO_APTA_ACIDA";
  } else {
    return "NO_APTA_ALCALINA";
  }
}

// -------------------- Leer distancia JSN-SR04T --------------------
float leerDistanciaCM() {
  digitalWrite(pinTrigger, LOW);
  delayMicroseconds(5);
  digitalWrite(pinTrigger, HIGH);
  delayMicroseconds(15);
  digitalWrite(pinTrigger, LOW);

  long duracion = pulseIn(pinEcho, HIGH, 30000);
  if (duracion == 0) return -1.0;

  return (duracion * 0.0343) / 2.0;
}

// -------------------- Leer pH del módulo PH014 --------------------
float leerPH() {
  long sumaADC = 0;
  const int muestras = 20;

  for (int i = 0; i < muestras; i++) {
    sumaADC += analogRead(pinPH);
    delay(10);
  }

  float promedioADC = sumaADC / (float)muestras;
  float voltaje = (promedioADC * Vcc) / 4095.0;

  // Conversión lineal estándar del módulo PH014
  float ph = (3.5 * voltaje) + offset_pH;
  return ph;
}

// -------------------- WiFi --------------------
void setup_wifi() {
  delay(10);
  Serial.println();
  Serial.print("Conectando a WiFi: ");
  Serial.println(ssid);

  WiFi.begin(ssid, password);

  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }

  Serial.println();
  Serial.println("WiFi conectado");
  Serial.print("IP de la ESP32: ");
  Serial.println(WiFi.localIP());
}

// -------------------- Reconexión MQTT --------------------
void reconnect() {
  while (!client.connected()) {
    Serial.print("Intentando conexion MQTT...");

    String clientId = "ESP32-PLUVIAL-";
    clientId += String(random(0xffff), HEX);

    if (client.connect(clientId.c_str())) {
      Serial.println("conectado");
    } else {
      Serial.print("fallo, rc=");
      Serial.print(client.state());
      Serial.println(" reintentando en 2 segundos");
      delay(2000);
    }
  }
}

void setup() {
  Serial.begin(115200);

  // Pines Ultrasónico
  pinMode(pinTrigger, OUTPUT);
  pinMode(pinEcho, INPUT);

  // ADC
  analogReadResolution(12);
  analogSetAttenuation(ADC_11db);

  // WiFi + MQTT
  setup_wifi();
  client.setServer(mqtt_server, mqtt_port);

  delay(1000);
}

void loop() {
  if (!client.connected()) {
    reconnect();
  }
  client.loop();

  unsigned long now = millis();
  if (now - lastMsg >= 2000) { // Muestreo cada 2 segundos
    lastMsg = now;
    idMuestra++;

    // 1. Medir nivel de agua
    float distancia = leerDistanciaCM();
    float nivelAguaCM = 0.0;
    float litrosActuales = 0.0;
    float porcentaje = 0.0;

    if (distancia > 0) {
      nivelAguaCM = DISTANCIA_SENSOR_FONDO_CM - distancia;
      if (nivelAguaCM < 0) nivelAguaCM = 0;
      if (nivelAguaCM > ALTO_MAX_AGUA_CM) nivelAguaCM = ALTO_MAX_AGUA_CM;

      float litrosGeom = (LARGO_CM * ANCHO_CM * nivelAguaCM) / 1000.0;
      litrosActuales = (litrosGeom > CAPACIDAD_MAX_L) ? CAPACIDAD_MAX_L : litrosGeom;
      porcentaje = (litrosActuales / CAPACIDAD_MAX_L) * 100.0;
    }

    // 2. Medir pH
    float valorPH = leerPH();

    // 3. Determinar estado de consumo humano
    String estado = obtenerEstadoAgua(valorPH, litrosActuales);

    // -------------------- Serial --------------------
    Serial.print("Muestra: ");
    Serial.print(idMuestra);
    Serial.print(" | Nivel: ");
    Serial.print(litrosActuales, 1);
    Serial.print(" L (");
    Serial.print(porcentaje, 1);
    Serial.print("%) | pH: ");
    Serial.print(valorPH, 2);
    Serial.print(" | Estado: ");
    Serial.println(estado);

    // -------------------- MQTT (hacia MariaDB / Grafana / Drive) --------------------
    char mensaje[150];
    snprintf(
      mensaje,
      sizeof(mensaje),
      "id=%d,litros=%.2f,porcentaje=%.1f,ph=%.2f,estado=%s",
      idMuestra,
      litrosActuales,
      porcentaje,
      valorPH,
      estado.c_str()
    );

    client.publish(mqtt_topic, mensaje);
  }
}