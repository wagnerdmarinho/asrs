#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>

//==========================
// CONFIGURACAO DO ACCESS POINT
//==========================
const char* ssid_ap = "ASRS";           // Nome da rede Wi-Fi que o ESP32 vai criar
const char* password_ap = "12345678";   // Senha da rede (mínimo 8 caracteres)

// IP fixo do Access Point
IPAddress ap_IP(192, 168, 4, 1);
IPAddress ap_gateway(192, 168, 4, 1);
IPAddress ap_subnet(255, 255, 255, 0);

//==========================
// LED INTERNO DO ESP32
//==========================
const int LED = 2;

//==========================
// SERVIDOR WEB
//==========================
WebServer server(80);

//==========================
// VARIAVEIS PARA ARMAZENAMENTO PERSISTENTE
//==========================
Preferences preferences;

//==========================
// CONFIGURACAO DOS MOTORES (NEMA 17 + TB6600)
//==========================
const int STEP_X = 26;
const int DIR_X = 25;
const int ENABLE_X = 27;
const int STEP_Z = 33;
const int DIR_Z = 32;
const int ENABLE_Z = 14;

// Sensores de fim de curso (NA - Normalmente Aberto)
const int ENDSTOP_X = 34;
const int ENDSTOP_Z = 35;

//==========================
// PINOS DO CONTROLE MANUAL
//==========================
const int SEL_AUTO = 4;        // Posição AUTO
const int SEL_MANUAL = 5;      // Posição MANUAL
const int SEL_EIXO_X = 15;     // Posição X
const int SEL_EIXO_Z = 16;     // Posição Z
const int SEL_RAPIDO = 17;     // Posição RÁPIDO
const int SEL_LENTO = 18;      // Posição LENTO
const int BTN_AVANCAR = 19;         // Botão avançar eixo
const int BTN_RECUAR = 21;          // Botão recuar eixo
const int BTN_ATUADOR_AVANCAR = 22; // Botão avançar atuador
const int BTN_ATUADOR_RECUAR = 23;  // Botão recuar atuador

//==========================
// VELOCIDADES PARA MODO MANUAL
//==========================
const int VEL_MANUAL_RAPIDO_US = 300;
const int VEL_MANUAL_LENTO_US = 1000;

//==========================
// DIREÇÃO DOS EIXOS
//==========================
const bool INVERTER_X = true;
const bool INVERTER_Z = false;

//==========================
// VELOCIDADES
//==========================
const int VELOCIDADE_MOVIMENTO_US = 300;
const int VELOCIDADE_REFERENCIAMENTO_US = 1500;
const int VELOCIDADE_MUITO_DEVAGAR = 2000;
const int VELOCIDADE_APROXIMACAO_US = 4000;
const int DELAY_APOS_ENABLE_MS = 5;

//==========================
// CONFIGURAÇÃO DAS RAMPAS
//==========================
const int VELOCIDADE_INICIAL_US = 2000;
const int VELOCIDADE_MAXIMA_US = 600;
const int PASSOS_ACELERACAO = 200;
const int PASSOS_DESACELERACAO = 200;

//==========================
// ATUADOR LINEAR (RELÉS) - ATIVO BAIXO
//==========================
const int ATUADOR_A = 12;
const int ATUADOR_B = 13;
const bool ATUADOR_INVERTIDO = false;

//==========================
// CALIBRACAO: 400 PASSOS/VOLTA
//==========================
const float PASSOS_POR_MM = 50.0;
const float TOLERANCIA_MM = 1.0;

//==========================
// VARIAVEIS DE POSICAO
//==========================
volatile long posicaoX = 0;
volatile long posicaoZ = 0;

//==========================
// VARIAVEIS PARA VALIDACAO DO ATUADOR
//==========================
unsigned long tempoAtuador = 0;
const int TEMPO_MAX_ATUADOR = 2000;

//==========================
// FLAG DE CANCELAMENTO
//==========================
volatile bool operacaoCancelada = false;

//==========================
// VARIAVEIS DO CONTROLE MANUAL
//==========================
bool modoManual = false;
bool atuadorAvancado = false;
bool btnAtuadorAvancarAnterior = false;
bool btnAtuadorRecuarAnterior = false;

//==========================
// ESTRUTURA DAS GAVETAS
//==========================
struct Gaveta {
  float posX;
  float posZ;
  String descricao;
  int quantidade;
};

Gaveta gavetas[17];

//==========================
// STATUS PARA O APLICATIVO
//==========================
enum AppStatus {
  STATUS_PRONTO = 1,
  STATUS_SEPARANDO = 2,
  STATUS_SEPARADA = 3,
  STATUS_DEPOSITANDO = 4
};

AppStatus appStatus = STATUS_PRONTO;

String getAppStatusText() {
  switch (appStatus) {
    case STATUS_PRONTO: return "PRONTO";
    case STATUS_SEPARANDO: return "SEPARANDO";
    case STATUS_SEPARADA: return "SEPARADA";
    case STATUS_DEPOSITANDO: return "DEPOSITANDO";
    default: return "DESCONHECIDO";
  }
}

String getAppStatusDescricao() {
  switch (appStatus) {
    case STATUS_PRONTO: return "Pronto para operacao";
    case STATUS_SEPARANDO: return "Gaveta em separacao";
    case STATUS_SEPARADA: return "Gaveta separada - Aguarde confirmacao";
    case STATUS_DEPOSITANDO: return "Gaveta em deposicao";
    default: return "Desconhecido";
  }
}

//==========================
// MAQUINA DE ESTADOS
//==========================
enum SistemaEstado {
  ESTADO_OCIOSO,
  ESTADO_REFERENCIANDO,
  ESTADO_MOVENDO_GAVETA,
  ESTADO_AGUARDANDO_CONFIRMACAO,
  ESTADO_FINALIZADO,
  ESTADO_CANCELADO
};

enum OperacaoEstado {
  OP_INICIO,
  OP_POSICIONAR_ABAIXO,
  OP_AVANCAR_ATUADOR,
  OP_SUBIR_6MM,
  OP_RECUAR_ATUADOR,
  OP_MOVER_RECUPERACAO,
  OP_AVANCAR_ATUADOR_RECUPERACAO,
  OP_DESCER_10MM,
  OP_AGUARDAR_CONFIRMACAO,
  OP_SUBIR_RECUPERACAO_MAIS_10,
  OP_RECUAR_ATUADOR_RECUPERACAO,
  OP_MOVER_GAVETA_ACIMA,
  OP_AVANCAR_ATUADOR_FINAL,
  OP_DESCER_6MM,
  OP_RECUAR_ATUADOR_FINAL,
  OP_FINALIZADO
};

SistemaEstado estadoSistema = ESTADO_OCIOSO;
OperacaoEstado estadoOperacao = OP_INICIO;
int gavetaSelecionada = -1;
bool operacaoEmAndamento = false;

//==========================
// FUNCOES DE CARREGAMENTO
//==========================
void carregarPosicoes() {
  preferences.begin("gavetas", false);
  for (int i = 0; i < 17; i++) {
    gavetas[i].posX = preferences.getFloat(("gx" + String(i)).c_str(), 0.0);
    gavetas[i].posZ = preferences.getFloat(("gz" + String(i)).c_str(), 0.0);
    gavetas[i].descricao = preferences.getString(("gd" + String(i)).c_str(), "");
    gavetas[i].quantidade = preferences.getInt(("gq" + String(i)).c_str(), 0);
  }
  posicaoX = preferences.getLong("posX_atual", 0);
  posicaoZ = preferences.getLong("posZ_atual", 0);
  preferences.end();
}

void salvarPosicao(int gaveta, float x, float z) {
  if (gaveta < 0 || gaveta >= 17) return;
  preferences.begin("gavetas", false);
  preferences.putFloat(("gx" + String(gaveta)).c_str(), x);
  preferences.putFloat(("gz" + String(gaveta)).c_str(), z);
  gavetas[gaveta].posX = x;
  gavetas[gaveta].posZ = z;
  preferences.end();
}

void salvarDetalhes(int gaveta, String descricao, int quantidade) {
  if (gaveta < 1 || gaveta >= 17) return;
  preferences.begin("gavetas", false);
  preferences.putString(("gd" + String(gaveta)).c_str(), descricao);
  preferences.putInt(("gq" + String(gaveta)).c_str(), quantidade);
  gavetas[gaveta].descricao = descricao;
  gavetas[gaveta].quantidade = quantidade;
  preferences.end();
}

void salvarPosicaoAtual() {
  preferences.begin("gavetas", false);
  preferences.putLong("posX_atual", posicaoX);
  preferences.putLong("posZ_atual", posicaoZ);
  preferences.end();
}

//==========================
// FUNCAO PARA ATUALIZAR STATUS DO APP
//==========================
void atualizarStatusApp(AppStatus novoStatus) {
  if (appStatus != novoStatus) {
    appStatus = novoStatus;
    Serial.print("📱 Status App: ");
    Serial.print(getAppStatusText());
    Serial.print(" - ");
    Serial.println(getAppStatusDescricao());
  }
}

//==========================
// ATUADOR
//==========================
void atuadorAvancar() {
  delay(1000);
  int nivel = ATUADOR_INVERTIDO ? HIGH : LOW;
  digitalWrite(ATUADOR_A, nivel);
  digitalWrite(ATUADOR_B, nivel);
  tempoAtuador = millis();
  atuadorAvancado = true;
  delay(1000);
}

void atuadorRecuar() {
  delay(1000);
  int nivel = ATUADOR_INVERTIDO ? LOW : HIGH;
  digitalWrite(ATUADOR_A, nivel);
  digitalWrite(ATUADOR_B, nivel);
  tempoAtuador = millis();
  atuadorAvancado = false;
  delay(1000);
}

bool atuadorTempoExcedido() {
  return (millis() - tempoAtuador > TEMPO_MAX_ATUADOR);
}

String getStatusAtuador() {
  int nivelAvancado = ATUADOR_INVERTIDO ? HIGH : LOW;
  int nivelRecuado = ATUADOR_INVERTIDO ? LOW : HIGH;
  int a = digitalRead(ATUADOR_A);
  int b = digitalRead(ATUADOR_B);
  if (a == nivelAvancado && b == nivelAvancado) return "AVANCADO";
  if (a == nivelRecuado && b == nivelRecuado) return "RECUADO";
  return "INDEFINIDO";
}

//==========================
// FUNCAO DE FILTRO PARA LEITURA DO SENSOR (DEBOUNCE)
//==========================
bool lerSensorComFiltro(int pino) {
  int contagem = 0;
  for (int i = 0; i < 5; i++) {
    if (digitalRead(pino) == LOW) contagem++;
    delayMicroseconds(100);
  }
  return (contagem >= 3);
}

bool sensorEstaAcionado(int pino) {
  return lerSensorComFiltro(pino);
}

//==========================
// FUNCAO PARA VERIFICAR CANCELAMENTO DURANTE MOVIMENTOS
//==========================
bool verificarCancelamento() {
  if (operacaoCancelada) {
    Serial.println("⚠️ Operacao cancelada pelo usuario!");
    
    digitalWrite(ENABLE_X, HIGH);
    digitalWrite(ENABLE_Z, HIGH);
    atuadorRecuar();
    
    estadoSistema = ESTADO_CANCELADO;
    operacaoEmAndamento = false;
    operacaoCancelada = false;
    
    atualizarStatusApp(STATUS_PRONTO);
    return true;
  }
  return false;
}

//==========================
// FUNÇÃO DE MOVIMENTO MANUAL DOS EIXOS
//==========================
void moverManual(int eixo, int direcao, int velocidade) {
  int stepPin, dirPin, enablePin;
  
  if (eixo == 0) {
    stepPin = STEP_X;
    dirPin = DIR_X;
    enablePin = ENABLE_X;
  } else {
    stepPin = STEP_Z;
    dirPin = DIR_Z;
    enablePin = ENABLE_Z;
  }
  
  digitalWrite(enablePin, LOW);
  delay(DELAY_APOS_ENABLE_MS);
  
  bool dir = (direcao > 0);
  if (eixo == 0 && INVERTER_X) dir = !dir;
  if (eixo == 1 && INVERTER_Z) dir = !dir;
  digitalWrite(dirPin, dir ? HIGH : LOW);
  
  digitalWrite(stepPin, HIGH);
  delayMicroseconds(velocidade);
  digitalWrite(stepPin, LOW);
  delayMicroseconds(velocidade);
  
  if (eixo == 0) {
    if (direcao > 0) posicaoX++;
    else posicaoX--;
  } else {
    if (direcao > 0) posicaoZ++;
    else posicaoZ--;
  }
  
  digitalWrite(enablePin, HIGH);
  salvarPosicaoAtual();
}

//==========================
// FUNÇÃO PARA PROCESSAR O MODO MANUAL
//==========================
void processarModoManual() {
  bool manualSelecionado = (digitalRead(SEL_MANUAL) == LOW);
  modoManual = manualSelecionado;
  
  if (!modoManual) return;
  
  bool eixoX = (digitalRead(SEL_EIXO_X) == LOW);
  int eixo = eixoX ? 0 : 1;
  
  bool rapido = (digitalRead(SEL_RAPIDO) == LOW);
  int velocidade = rapido ? VEL_MANUAL_RAPIDO_US : VEL_MANUAL_LENTO_US;
  
  bool btnAvancar = (digitalRead(BTN_AVANCAR) == LOW);
  bool btnRecuar = (digitalRead(BTN_RECUAR) == LOW);
  
  if (btnAvancar) {
    moverManual(eixo, 1, velocidade);
  }
  
  if (btnRecuar) {
    moverManual(eixo, -1, velocidade);
  }
  
  bool btnAtuadorAvancar = (digitalRead(BTN_ATUADOR_AVANCAR) == LOW);
  bool btnAtuadorRecuar = (digitalRead(BTN_ATUADOR_RECUAR) == LOW);
  
  if (btnAtuadorAvancar && !btnAtuadorAvancarAnterior) {
    if (!atuadorAvancado) {
      atuadorAvancar();
      Serial.println("🔧 Atuador: AVANÇADO (manual)");
    }
  }
  
  if (btnAtuadorRecuar && !btnAtuadorRecuarAnterior) {
    if (atuadorAvancado) {
      atuadorRecuar();
      Serial.println("🔧 Atuador: RECUADO (manual)");
    }
  }
  
  btnAtuadorAvancarAnterior = btnAtuadorAvancar;
  btnAtuadorRecuarAnterior = btnAtuadorRecuar;
}

//==========================
// FUNÇÃO DE MOVIMENTO SIMULTÂNEO DOS EIXOS (INTERPOLAÇÃO)
//==========================
void moverEixosSimultaneo(float alvoX, float alvoZ) {
  long alvoPassosX = (long)(alvoX * PASSOS_POR_MM);
  long alvoPassosZ = (long)(alvoZ * PASSOS_POR_MM);
  
  long diferencaX = alvoPassosX - posicaoX;
  long diferencaZ = alvoPassosZ - posicaoZ;
  
  long passosX = abs(diferencaX);
  long passosZ = abs(diferencaZ);
  
  if (passosX == 0 && passosZ == 0) return;
  
  long passosMestre = max(passosX, passosZ);
  
  if (passosX > 0) {
    digitalWrite(ENABLE_X, LOW);
    bool dirX = (diferencaX > 0);
    if (INVERTER_X) dirX = !dirX;
    digitalWrite(DIR_X, dirX ? HIGH : LOW);
  }
  
  if (passosZ > 0) {
    digitalWrite(ENABLE_Z, LOW);
    bool dirZ = (diferencaZ > 0);
    if (INVERTER_Z) dirZ = !dirZ;
    digitalWrite(DIR_Z, dirZ ? HIGH : LOW);
  }
  
  delay(DELAY_APOS_ENABLE_MS);
  
  long passosFeitosX = 0;
  long passosFeitosZ = 0;
  
  bool afastandoX = (diferencaX > 0);
  bool afastandoZ = (diferencaZ > 0);
  
  long passosAceleracao = min((long)PASSOS_ACELERACAO, passosMestre / 3);
  long passosDesaceleracao = min((long)PASSOS_DESACELERACAO, passosMestre / 3);
  long passosVelocidadeMaxima = passosMestre - passosAceleracao - passosDesaceleracao;
  
  for (long i = 0; i < passosMestre; i++) {
    if (verificarCancelamento()) return;
    
    int velocidadeAtual;
    if (i < passosAceleracao) {
      velocidadeAtual = VELOCIDADE_INICIAL_US - 
                       ((VELOCIDADE_INICIAL_US - VELOCIDADE_MAXIMA_US) * i / passosAceleracao);
    } else if (i < passosAceleracao + passosVelocidadeMaxima) {
      velocidadeAtual = VELOCIDADE_MAXIMA_US;
    } else {
      long posicaoDesaceleracao = i - (passosAceleracao + passosVelocidadeMaxima);
      velocidadeAtual = VELOCIDADE_MAXIMA_US + 
                       ((VELOCIDADE_INICIAL_US - VELOCIDADE_MAXIMA_US) * posicaoDesaceleracao / passosDesaceleracao);
    }
    
    bool darPassoX = false;
    bool darPassoZ = false;
    
    if (passosX > 0) {
      long alvoX = (i * passosX) / passosMestre;
      if (alvoX > passosFeitosX) {
        darPassoX = true;
        passosFeitosX++;
      }
    }
    
    if (passosZ > 0) {
      long alvoZ = (i * passosZ) / passosMestre;
      if (alvoZ > passosFeitosZ) {
        darPassoZ = true;
        passosFeitosZ++;
      }
    }
    
    if (darPassoX) digitalWrite(STEP_X, HIGH);
    if (darPassoZ) digitalWrite(STEP_Z, HIGH);
    
    delayMicroseconds(velocidadeAtual);
    
    if (darPassoX) {
      digitalWrite(STEP_X, LOW);
      (diferencaX > 0) ? posicaoX++ : posicaoX--;
    }
    if (darPassoZ) {
      digitalWrite(STEP_Z, LOW);
      (diferencaZ > 0) ? posicaoZ++ : posicaoZ--;
    }
    
    delayMicroseconds(velocidadeAtual);
    
    if (i % 100 == 0) {
      if (!afastandoX && passosX > 0) {
        if (sensorEstaAcionado(ENDSTOP_X)) {
          posicaoX = 0;
          salvarPosicaoAtual();
          digitalWrite(ENABLE_X, HIGH);
          digitalWrite(ENABLE_Z, HIGH);
          return;
        }
      }
      if (!afastandoZ && passosZ > 0) {
        if (sensorEstaAcionado(ENDSTOP_Z)) {
          posicaoZ = 0;
          salvarPosicaoAtual();
          digitalWrite(ENABLE_X, HIGH);
          digitalWrite(ENABLE_Z, HIGH);
          return;
        }
      }
      server.handleClient();
      yield();
    }
  }
  
  if (passosX > 0) digitalWrite(ENABLE_X, HIGH);
  if (passosZ > 0) digitalWrite(ENABLE_Z, HIGH);
  
  salvarPosicaoAtual();
}

//==========================
// FUNCOES DE MOVIMENTO INDIVIDUAL
//==========================
void moverParaX(float alvoMM) {
  long alvoPassos = (long)(alvoMM * PASSOS_POR_MM);
  long diferenca = alvoPassos - posicaoX;
  long passos = abs(diferenca);
  
  if (passos == 0) return;
  
  digitalWrite(ENABLE_X, LOW);
  delay(DELAY_APOS_ENABLE_MS);
  
  bool dirX = (diferenca > 0);
  if (INVERTER_X) dirX = !dirX;
  digitalWrite(DIR_X, dirX ? HIGH : LOW);
  
  bool afastandoDoSensor = (diferenca > 0);
  
  long passosAceleracao = min((long)PASSOS_ACELERACAO, passos / 3);
  long passosDesaceleracao = min((long)PASSOS_DESACELERACAO, passos / 3);
  long passosVelocidadeMaxima = passos - passosAceleracao - passosDesaceleracao;
  
  for (long i = 0; i < passos; i++) {
    if (verificarCancelamento()) return;
    
    int velocidadeAtual;
    if (i < passosAceleracao) {
      velocidadeAtual = VELOCIDADE_INICIAL_US - 
                       ((VELOCIDADE_INICIAL_US - VELOCIDADE_MAXIMA_US) * i / passosAceleracao);
    } else if (i < passosAceleracao + passosVelocidadeMaxima) {
      velocidadeAtual = VELOCIDADE_MAXIMA_US;
    } else {
      long posicaoDesaceleracao = i - (passosAceleracao + passosVelocidadeMaxima);
      velocidadeAtual = VELOCIDADE_MAXIMA_US + 
                       ((VELOCIDADE_INICIAL_US - VELOCIDADE_MAXIMA_US) * posicaoDesaceleracao / passosDesaceleracao);
    }
    
    digitalWrite(STEP_X, HIGH);
    delayMicroseconds(velocidadeAtual);
    digitalWrite(STEP_X, LOW);
    delayMicroseconds(velocidadeAtual);
    
    (diferenca > 0) ? posicaoX++ : posicaoX--;
    
    if (i % 50 == 0) {
      if (!afastandoDoSensor) {
        if (sensorEstaAcionado(ENDSTOP_X)) {
          posicaoX = 0;
          salvarPosicaoAtual();
          digitalWrite(ENABLE_X, HIGH);
          return;
        }
      }
      server.handleClient();
      yield();
    }
  }
  
  digitalWrite(ENABLE_X, HIGH);
  salvarPosicaoAtual();
}

void moverParaZ(float alvoMM) {
  long alvoPassos = (long)(alvoMM * PASSOS_POR_MM);
  long diferenca = alvoPassos - posicaoZ;
  long passos = abs(diferenca);
  
  if (passos == 0) return;
  
  digitalWrite(ENABLE_Z, LOW);
  delay(DELAY_APOS_ENABLE_MS);
  
  bool dirZ = (diferenca > 0);
  if (INVERTER_Z) dirZ = !dirZ;
  digitalWrite(DIR_Z, dirZ ? HIGH : LOW);
  
  bool afastandoDoSensor = (diferenca > 0);
  
  long passosAceleracao = min((long)PASSOS_ACELERACAO, passos / 3);
  long passosDesaceleracao = min((long)PASSOS_DESACELERACAO, passos / 3);
  long passosVelocidadeMaxima = passos - passosAceleracao - passosDesaceleracao;
  
  for (long i = 0; i < passos; i++) {
    if (verificarCancelamento()) return;
    
    int velocidadeAtual;
    if (i < passosAceleracao) {
      velocidadeAtual = VELOCIDADE_INICIAL_US - 
                       ((VELOCIDADE_INICIAL_US - VELOCIDADE_MAXIMA_US) * i / passosAceleracao);
    } else if (i < passosAceleracao + passosVelocidadeMaxima) {
      velocidadeAtual = VELOCIDADE_MAXIMA_US;
    } else {
      long posicaoDesaceleracao = i - (passosAceleracao + passosVelocidadeMaxima);
      velocidadeAtual = VELOCIDADE_MAXIMA_US + 
                       ((VELOCIDADE_INICIAL_US - VELOCIDADE_MAXIMA_US) * posicaoDesaceleracao / passosDesaceleracao);
    }
    
    digitalWrite(STEP_Z, HIGH);
    delayMicroseconds(velocidadeAtual);
    digitalWrite(STEP_Z, LOW);
    delayMicroseconds(velocidadeAtual);
    
    (diferenca > 0) ? posicaoZ++ : posicaoZ--;
    
    if (i % 50 == 0) {
      if (!afastandoDoSensor) {
        if (sensorEstaAcionado(ENDSTOP_Z)) {
          posicaoZ = 0;
          salvarPosicaoAtual();
          digitalWrite(ENABLE_Z, HIGH);
          return;
        }
      }
      server.handleClient();
      yield();
    }
  }
  
  digitalWrite(ENABLE_Z, HIGH);
  salvarPosicaoAtual();
}

bool posicaoXAlcancada(float alvoMM) {
  return (abs(posicaoX - (long)(alvoMM * PASSOS_POR_MM)) <= (long)(TOLERANCIA_MM * PASSOS_POR_MM));
}

bool posicaoZAlcancada(float alvoMM) {
  return (abs(posicaoZ - (long)(alvoMM * PASSOS_POR_MM)) <= (long)(TOLERANCIA_MM * PASSOS_POR_MM));
}

//==========================
// FUNCAO DE REFERENCIAMENTO
//==========================
void referenciarEixo(int stepPin, int dirPin, int enablePin, int endstopPin, volatile long &posicao) {
  digitalWrite(enablePin, LOW);
  delay(DELAY_APOS_ENABLE_MS);

  bool inverter = false;
  if (stepPin == STEP_X) inverter = INVERTER_X;
  if (stepPin == STEP_Z) inverter = INVERTER_Z;

  Serial.println("Iniciando referenciamento...");
  
  Serial.println("  Etapa 1: Recuando ate acionar o fim de curso...");
  digitalWrite(dirPin, inverter ? HIGH : LOW);
  
  int passos = 0;
  while (!sensorEstaAcionado(endstopPin)) {
    if (verificarCancelamento()) return;
    
    digitalWrite(stepPin, HIGH);
    delayMicroseconds(VELOCIDADE_REFERENCIAMENTO_US);
    digitalWrite(stepPin, LOW);
    delayMicroseconds(VELOCIDADE_REFERENCIAMENTO_US);
    posicao--;
    passos++;
    
    if (passos % 100 == 0) {
      Serial.print("    Passos: ");
      Serial.print(passos);
      Serial.print(" | Sensor: ");
      Serial.println(sensorEstaAcionado(endstopPin) ? "ACIONADO" : "LIVRE");
      yield();
    }
    
    if (passos > 20000) {
      Serial.println("⚠️ ERRO: Limite de passos excedido!");
      digitalWrite(enablePin, HIGH);
      return;
    }
  }
  
  Serial.print("  ✅ Sensor acionado apos ");
  Serial.print(passos);
  Serial.println(" passos");
  delay(100);
  
  Serial.println("  Etapa 2: Afastando do fim de curso (400 passos)...");
  digitalWrite(dirPin, inverter ? LOW : HIGH);
  
  for (int i = 0; i < 400; i++) {
    if (verificarCancelamento()) return;
    
    digitalWrite(stepPin, HIGH);
    delayMicroseconds(VELOCIDADE_MUITO_DEVAGAR);
    digitalWrite(stepPin, LOW);
    delayMicroseconds(VELOCIDADE_MUITO_DEVAGAR);
    posicao++;
    if (i % 100 == 0) yield();
  }
  delay(100);
  
  Serial.println("  Etapa 3: Aproximacao fina (muito devagar)...");
  digitalWrite(dirPin, inverter ? HIGH : LOW);
  
  passos = 0;
  while (!sensorEstaAcionado(endstopPin)) {
    if (verificarCancelamento()) return;
    
    digitalWrite(stepPin, HIGH);
    delayMicroseconds(VELOCIDADE_APROXIMACAO_US);
    digitalWrite(stepPin, LOW);
    delayMicroseconds(VELOCIDADE_APROXIMACAO_US);
    posicao--;
    passos++;
    
    if (passos % 50 == 0) yield();
  }
  
  Serial.print("  ✅ Sensor acionado na aproximacao fina apos ");
  Serial.print(passos);
  Serial.println(" passos");
  delay(100);
  
  Serial.println("  🔓 Liberando o sensor...");
  digitalWrite(dirPin, inverter ? LOW : HIGH);
  
  for (int i = 0; i < 100; i++) {
    digitalWrite(stepPin, HIGH);
    delayMicroseconds(VELOCIDADE_MUITO_DEVAGAR);
    digitalWrite(stepPin, LOW);
    delayMicroseconds(VELOCIDADE_MUITO_DEVAGAR);
    yield();
  }
  
  delay(100);
  
  if (sensorEstaAcionado(endstopPin)) {
    Serial.println("  ⚠️ AVISO: Sensor ainda acionado!");
  } else {
    Serial.println("  ✅ Sensor liberado!");
  }
  
  posicao = 0;
  salvarPosicaoAtual();
  Serial.println("  ✅ Posicao zerada!");
  
  digitalWrite(enablePin, HIGH);
  Serial.println("✅ Referenciamento concluido!");
}

void referenciarX() {
  Serial.println("Referenciando eixo X...");
  referenciarEixo(STEP_X, DIR_X, ENABLE_X, ENDSTOP_X, posicaoX);
}

void referenciarZ() {
  Serial.println("Referenciando eixo Z...");
  referenciarEixo(STEP_Z, DIR_Z, ENABLE_Z, ENDSTOP_Z, posicaoZ);
}

void referenciarTodos() {
  if (operacaoEmAndamento) return;
  estadoSistema = ESTADO_REFERENCIANDO;
  referenciarX();
  referenciarZ();
  estadoSistema = ESTADO_OCIOSO;
}

//==========================
// FUNCAO PARA CANCELAR OPERACAO
//==========================
void cancelarOperacao() {
  if (!operacaoEmAndamento) {
    Serial.println("Nenhuma operacao em andamento para cancelar.");
    return;
  }
  
  Serial.println(" Cancelando operacao em andamento...");
  operacaoCancelada = true;
  
  int timeout = 0;
  while (operacaoCancelada && operacaoEmAndamento && timeout < 100) {
    verificarCancelamento();
    server.handleClient(); 
    delay(10);
    timeout++;
  }
  
  if (estadoSistema == ESTADO_CANCELADO) {
    Serial.println("✅ Operacao cancelada com sucesso!");
  } else {
    Serial.println("⚠️ Cancelamento em processo...");
  }
}

//==========================
// MAQUINA DE ESTADOS - OPERACAO
//==========================
void iniciarOperacao(int gaveta) {
  if (modoManual) {
    Serial.println("⚠️ Comando ignorado: modo MANUAL ativo!");
    return;
  }
  
  if (operacaoEmAndamento || gaveta < 1 || gaveta >= 17) return;
  
  operacaoCancelada = false;
  gavetaSelecionada = gaveta;
  operacaoEmAndamento = true;
  estadoOperacao = OP_INICIO;
  estadoSistema = ESTADO_MOVENDO_GAVETA;
  
  atualizarStatusApp(STATUS_SEPARANDO);
  
  executarProximaEtapa();
}

void executarProximaEtapa() {
  if (verificarCancelamento()) return;
  
  float posX = gavetas[gavetaSelecionada].posX;
  float posZ = gavetas[gavetaSelecionada].posZ;
  float recX = gavetas[0].posX;
  float recZ = gavetas[0].posZ;
  
  switch (estadoOperacao) {
    case OP_INICIO:
      moverEixosSimultaneo(posX, posZ - 3.0);
      estadoOperacao = OP_POSICIONAR_ABAIXO;
      break;
    case OP_POSICIONAR_ABAIXO:
      if (posicaoXAlcancada(posX) && posicaoZAlcancada(posZ - 3.0)) {
        atuadorAvancar();
        estadoOperacao = OP_AVANCAR_ATUADOR;
      }
      break;
    case OP_AVANCAR_ATUADOR:
      if (atuadorTempoExcedido()) {
        moverParaZ(posZ + 6.0);
        estadoOperacao = OP_SUBIR_6MM;
      }
      break;
    case OP_SUBIR_6MM:
      if (posicaoZAlcancada(posZ + 6.0)) {
        atuadorRecuar();
        estadoOperacao = OP_RECUAR_ATUADOR;
      }
      break;
    case OP_RECUAR_ATUADOR:
      if (atuadorTempoExcedido()) {
        moverEixosSimultaneo(recX, recZ + 10.0);
        estadoOperacao = OP_MOVER_RECUPERACAO;
      }
      break;
    case OP_MOVER_RECUPERACAO:
      if (posicaoXAlcancada(recX) && posicaoZAlcancada(recZ + 10.0)) {
        atuadorAvancar();
        estadoOperacao = OP_AVANCAR_ATUADOR_RECUPERACAO;
      }
      break;
    case OP_AVANCAR_ATUADOR_RECUPERACAO:
      if (atuadorTempoExcedido()) {
        moverParaZ(recZ - 10.0);
        estadoOperacao = OP_DESCER_10MM;
      }
      break;
    case OP_DESCER_10MM:
      if (posicaoZAlcancada(recZ - 10.0)) {
        atualizarStatusApp(STATUS_SEPARADA);
        estadoSistema = ESTADO_AGUARDANDO_CONFIRMACAO;
        estadoOperacao = OP_AGUARDAR_CONFIRMACAO;
      }
      break;
    case OP_AGUARDAR_CONFIRMACAO:
      break;
    case OP_SUBIR_RECUPERACAO_MAIS_10:
      if (posicaoZAlcancada(recZ + 10.0)) {
        atuadorRecuar();
        estadoOperacao = OP_RECUAR_ATUADOR_RECUPERACAO;
      }
      break;
    case OP_RECUAR_ATUADOR_RECUPERACAO:
      if (atuadorTempoExcedido()) {
        atualizarStatusApp(STATUS_DEPOSITANDO);
        moverEixosSimultaneo(posX, posZ + 3.0);
        estadoOperacao = OP_MOVER_GAVETA_ACIMA;
      }
      break;
    case OP_MOVER_GAVETA_ACIMA:
      if (posicaoXAlcancada(posX) && posicaoZAlcancada(posZ + 3.0)) {
        atuadorAvancar();
        estadoOperacao = OP_AVANCAR_ATUADOR_FINAL;
      }
      break;
    case OP_AVANCAR_ATUADOR_FINAL:
      if (atuadorTempoExcedido()) {
        moverParaZ(posZ - 3.0);
        estadoOperacao = OP_DESCER_6MM;
      }
      break;
    case OP_DESCER_6MM:
      if (posicaoZAlcancada(posZ - 3.0)) {
        atuadorRecuar();
        estadoOperacao = OP_RECUAR_ATUADOR_FINAL;
      }
      break;
    case OP_RECUAR_ATUADOR_FINAL:
      if (atuadorTempoExcedido()) {
        estadoOperacao = OP_FINALIZADO;
        executarProximaEtapa();
      }
      break;
    case OP_FINALIZADO:
      estadoSistema = ESTADO_FINALIZADO;
      operacaoEmAndamento = false;
      atualizarStatusApp(STATUS_PRONTO);
      break;
  }
}

void confirmarOperacao() {
  if (estadoOperacao == OP_AGUARDAR_CONFIRMACAO) {
    float recZ = gavetas[0].posZ;
    estadoOperacao = OP_SUBIR_RECUPERACAO_MAIS_10;
    moverParaZ(recZ + 10.0);
  }
}

//==========================
// ROTAS PARA O APP
//==========================
void comandoStatusApp() {
  String resposta = String(appStatus);
  server.send(200, "text/plain", resposta);
}

void comandoGavetaAtual() {
  String resposta = String(gavetaSelecionada);
  server.send(200, "text/plain", resposta);
}

//==========================
// ROTA PARA CONSULTAR O MODO ATUAL
//==========================
void comandoModoAtual() {
  String resposta = modoManual ? "MANUAL" : "AUTO";
  server.send(200, "text/plain", resposta);
}

//==========================
// FUNCOES WEB
//==========================
void atualizarPosicaoAtual() {
  if (server.hasArg("x") && server.hasArg("z")) {
    float x = server.arg("x").toFloat();
    float z = server.arg("z").toFloat();
    posicaoX = (long)(x * PASSOS_POR_MM);
    posicaoZ = (long)(z * PASSOS_POR_MM);
    salvarPosicaoAtual();
    server.send(200, "text/plain", "Posicao atualizada: X=" + String(x) + " mm, Z=" + String(z) + " mm");
  } else {
    String resposta = "Posicao atual: X=" + String(posicaoX / PASSOS_POR_MM) + " mm, Z=" + String(posicaoZ / PASSOS_POR_MM) + " mm";
    server.send(200, "text/plain", resposta);
  }
}

void comandoReferenciar() {
  if (modoManual) {
    server.send(400, "text/plain", "Comando bloqueado: modo MANUAL ativo");
    return;
  }
  
  if (server.hasArg("eixo")) {
    String eixo = server.arg("eixo");
    if (eixo == "x") { referenciarX(); server.send(200, "text/plain", "Referenciando eixo X..."); }
    else if (eixo == "z") { referenciarZ(); server.send(200, "text/plain", "Referenciando eixo Z..."); }
    else { server.send(400, "text/plain", "Eixo invalido. Use 'x' ou 'z'"); }
  } else {
    referenciarTodos();
    server.send(200, "text/plain", "Referenciando todos os eixos...");
  }
}

void comandoMoverX() {
  if (modoManual) {
    server.send(400, "text/plain", "Comando bloqueado: modo MANUAL ativo");
    return;
  }
  if (server.hasArg("valor")) {
    float valor = server.arg("valor").toFloat();
    moverParaX(valor);
    server.send(200, "text/plain", "Movendo X para: " + String(valor) + " mm");
  } else { server.send(400, "text/plain", "Parametro 'valor' obrigatorio"); }
}

void comandoMoverZ() {
  if (modoManual) {
    server.send(400, "text/plain", "Comando bloqueado: modo MANUAL ativo");
    return;
  }
  if (server.hasArg("valor")) {
    float valor = server.arg("valor").toFloat();
    moverParaZ(valor);
    server.send(200, "text/plain", "Movendo Z para: " + String(valor) + " mm");
  } else { server.send(400, "text/plain", "Parametro 'valor' obrigatorio"); }
}

void comandoMoverXZ() {
  if (modoManual) {
    server.send(400, "text/plain", "Comando bloqueado: modo MANUAL ativo");
    return;
  }
  if (server.hasArg("x") && server.hasArg("z")) {
    float x = server.arg("x").toFloat();
    float z = server.arg("z").toFloat();
    moverEixosSimultaneo(x, z);
    server.send(200, "text/plain", "Movendo X=" + String(x) + " e Z=" + String(z) + " simultaneamente");
  } else { server.send(400, "text/plain", "Parametros 'x' e 'z' obrigatorios"); }
}

void comandoAtuadorAvancar() {
  if (modoManual) {
    server.send(400, "text/plain", "Comando bloqueado: modo MANUAL ativo");
    return;
  }
  atuadorAvancar();
  server.send(200, "text/plain", "ATUADOR: AVANCANDO");
}

void comandoAtuadorRecuar() {
  if (modoManual) {
    server.send(400, "text/plain", "Comando bloqueado: modo MANUAL ativo");
    return;
  }
  atuadorRecuar();
  server.send(200, "text/plain", "ATUADOR: RECUANDO");
}

void comandoAtuadorStatus() {
  server.send(200, "text/plain", "Atuador: " + getStatusAtuador());
}

void comandoIniciarOperacao() {
  if (modoManual) {
    server.send(400, "text/plain", "Comando bloqueado: modo MANUAL ativo");
    return;
  }
  
  if (server.hasArg("g")) {
    int gaveta = server.arg("g").toInt();
    if (gaveta < 1 || gaveta >= 17) {
      server.send(400, "text/plain", "Gaveta invalida. Use 1 a 16");
      return;
    }
    iniciarOperacao(gaveta);
    server.send(200, "text/plain", "Operacao iniciada para gaveta " + String(gaveta));
  } else { server.send(400, "text/plain", "Parametro 'g' (gaveta) e obrigatorio"); }
}

void comandoConfirmar() {
  if (modoManual) {
    server.send(400, "text/plain", "Comando bloqueado: modo MANUAL ativo");
    return;
  }
  confirmarOperacao();
  server.send(200, "text/plain", "Confirmacao recebida!");
}

void comandoCancelar() {
  cancelarOperacao();
  
  String resposta;
  if (estadoSistema == ESTADO_CANCELADO) {
    resposta = "Operacao cancelada com sucesso! Sistema pronto.";
  } else {
    resposta = "Solicitacao de cancelamento enviada. Aguarde...";
  }
  server.send(200, "text/plain", resposta);
}

void comandoStatus() {
  String status = "Sistema: ";
  switch (estadoSistema) {
    case ESTADO_OCIOSO: status += "OCIOSO"; break;
    case ESTADO_REFERENCIANDO: status += "REFERENCIANDO"; break;
    case ESTADO_MOVENDO_GAVETA: status += "MOVENDO_GAVETA"; break;
    case ESTADO_AGUARDANDO_CONFIRMACAO: status += "AGUARDANDO_CONFIRMACAO"; break;
    case ESTADO_FINALIZADO: status += "FINALIZADO"; break;
    case ESTADO_CANCELADO: status += "CANCELADO"; break;
  }
  status += "\nModo: " + String(modoManual ? "MANUAL" : "AUTO");
  status += "\nGaveta: " + String(gavetaSelecionada) + "\nOperacao: " + String(operacaoEmAndamento ? "SIM" : "NAO");
  status += "\nX: " + String(posicaoX / PASSOS_POR_MM) + " mm\nZ: " + String(posicaoZ / PASSOS_POR_MM) + " mm";
  status += "\nAtuador: " + getStatusAtuador();
  status += "\n\n📱 STATUS APP: " + String(appStatus) + " - " + getAppStatusDescricao();
  server.send(200, "text/plain", status);
}

void comandoStatusEixos() {
  String status = "Eixo X:\n  Posicao: " + String(posicaoX / PASSOS_POR_MM) + " mm\n  Fim de curso: " + String(digitalRead(ENDSTOP_X) == HIGH ? "ACIONADO" : "LIVRE");
  status += "\nEixo Z:\n  Posicao: " + String(posicaoZ / PASSOS_POR_MM) + " mm\n  Fim de curso: " + String(digitalRead(ENDSTOP_Z) == HIGH ? "ACIONADO" : "LIVRE");
  status += "\nAtuador: " + getStatusAtuador();
  status += "\nModo: " + String(modoManual ? "MANUAL" : "AUTO");
  status += "\n\n📱 STATUS APP: " + String(appStatus) + " - " + getAppStatusDescricao();
  server.send(200, "text/plain", status);
}

void resetarEixos() {
  posicaoX = 0; posicaoZ = 0;
  salvarPosicaoAtual();
  server.send(200, "text/plain", "Posicao dos eixos resetada para 0");
}

void statusESP() { server.send(200, "text/plain", "ONLINE"); }

void paginaInicial() {
  String msg = "ESP32 ONLINE - Sistema de Gavetas\n";
  msg += "================================\n";
  msg += "WiFi: " + String(ssid_ap) + "\n";
  msg += "IP: " + ap_IP.toString() + "\n";
  msg += "Modo atual: " + String(modoManual ? "MANUAL" : "AUTO") + "\n";
  msg += "/eixos/referenciar - Referencia todos\n";
  msg += "/eixos/moverx?valor=50 - Move X\n";
  msg += "/eixos/moverz?valor=30 - Move Z\n";
  msg += "/eixos/moverxz?x=50&z=30 - Move X e Z simultaneamente\n";
  msg += "/eixos/operacao?g=1 - Buscar gaveta\n";
  msg += "/eixos/confirmar - Confirmar etapa\n";
  msg += "/eixos/cancelar - Cancelar operacao atual\n";
  msg += "/eixos/status - Status completo\n";
  msg += "/eixos/status_app - Status para o app\n";
  msg += "/modo/atual - Consultar modo (AUTO/MANUAL)\n";
  msg += "/atuador/avancar - Avanca atuador\n";
  msg += "/atuador/recuar - Recua atuador";
  server.send(200, "text/plain", msg);
}

void ligarLED() { digitalWrite(LED, HIGH); server.send(200, "text/plain", "LED LIGADO"); }
void desligarLED() { digitalWrite(LED, LOW); server.send(200, "text/plain", "LED DESLIGADO"); }

void gerenciarGaveta() {
  if (server.hasArg("g")) {
    int g = server.arg("g").toInt();
    if (g < 0 || g >= 17) { server.send(400, "text/plain", "Gaveta invalida. Use 0 a 16"); return; }
    if (server.hasArg("x") && server.hasArg("z")) {
      float x = server.arg("x").toFloat(), z = server.arg("z").toFloat();
      salvarPosicao(g, x, z);
      server.send(200, "text/plain", "Posicao da gaveta " + String(g) + " salva: X=" + String(x) + ", Z=" + String(z));
    } else {
      String r = "Gaveta " + String(g) + ": X=" + String(gavetas[g].posX) + ", Z=" + String(gavetas[g].posZ);
      if (g >= 1) r += ", Desc=" + gavetas[g].descricao + ", Qtd=" + String(gavetas[g].quantidade);
      server.send(200, "text/plain", r);
    }
  } else { server.send(400, "text/plain", "Parametro 'g' obrigatorio"); }
}

void gerenciarDetalhesGaveta() {
  if (server.hasArg("g")) {
    int g = server.arg("g").toInt();
    if (g < 1 || g >= 17) { server.send(400, "text/plain", "Gaveta invalida. Use 1 a 16"); return; }
    if (server.hasArg("d") && server.hasArg("q")) {
      String d = server.arg("d"); int q = server.arg("q").toInt();
      if (q < 0) { server.send(400, "text/plain", "Quantidade nao pode ser negativa"); return; }
      salvarDetalhes(g, d, q);
      server.send(200, "text/plain", "Detalhes da gaveta " + String(g) + " salva: Desc=" + d + ", Qtd=" + String(q));
    } else if (server.hasArg("d")) {
      salvarDetalhes(g, server.arg("d"), gavetas[g].quantidade);
      server.send(200, "text/plain", "Descricao da gaveta " + String(g) + " salva: " + server.arg("d"));
    } else if (server.hasArg("q")) {
      int q = server.arg("q").toInt();
      if (q < 0) { server.send(400, "text/plain", "Quantidade nao pode ser negativa"); return; }
      salvarDetalhes(g, gavetas[g].descricao, q);
      server.send(200, "text/plain", "Quantidade da gaveta " + String(g) + " salva: " + String(q));
    } else {
      server.send(200, "text/plain", "Gaveta " + String(g) + ": Desc=" + gavetas[g].descricao + ", Qtd=" + String(gavetas[g].quantidade));
    }
  } else { server.send(400, "text/plain", "Parametro 'g' obrigatorio"); }
}

void consultarTodasGavetas() {
  String r = "POSICOES DAS GAVETAS:\n========================\n";
  for (int i = 0; i < 17; i++) r += "Gaveta " + String(i) + ": X=" + String(gavetas[i].posX) + ", Z=" + String(gavetas[i].posZ) + "\n";
  server.send(200, "text/plain", r);
}

void consultarDetalhesGavetas() {
  String r = "DETALHES DAS GAVETAS:\n========================================\n";
  for (int i = 1; i < 17; i++) r += "Gaveta " + String(i) + ": Desc=" + gavetas[i].descricao + ", Qtd=" + String(gavetas[i].quantidade) + "\n";
  server.send(200, "text/plain", r);
}

void resetarPosicoes() {
  preferences.begin("gavetas", false);
  for (int i = 0; i < 17; i++) {
    preferences.putFloat(("gx" + String(i)).c_str(), 0.0);
    preferences.putFloat(("gz" + String(i)).c_str(), 0.0);
    gavetas[i].posX = 0.0; gavetas[i].posZ = 0.0;
  }
  preferences.end();
  server.send(200, "text/plain", "Posicoes resetadas para 0");
}

void resetarDetalhes() {
  preferences.begin("gavetas", false);
  for (int i = 1; i < 17; i++) {
    preferences.putString(("gd" + String(i)).c_str(), "");
    preferences.putInt(("gq" + String(i)).c_str(), 0);
    gavetas[i].descricao = ""; gavetas[i].quantidade = 0;
  }
  preferences.end();
  server.send(200, "text/plain", "Descricoes e quantidades resetadas");
}

void resetarGavetas() {
  preferences.begin("gavetas", false);
  preferences.clear();
  preferences.end();
  for (int i = 0; i < 17; i++) {
    gavetas[i].posX = 0.0; gavetas[i].posZ = 0.0;
    gavetas[i].descricao = ""; gavetas[i].quantidade = 0;
  }
  server.send(200, "text/plain", "Tudo resetado");
}

void paginaNaoEncontrada() { server.send(404, "text/plain", "Comando inexistente"); }

//==========================
// SETUP
//==========================
void setup() {
  Serial.begin(115200);

  delay(3000);

  pinMode(LED, OUTPUT);
  digitalWrite(LED, LOW);

  pinMode(STEP_X, OUTPUT); pinMode(DIR_X, OUTPUT); pinMode(ENABLE_X, OUTPUT);
  pinMode(STEP_Z, OUTPUT); pinMode(DIR_Z, OUTPUT); pinMode(ENABLE_Z, OUTPUT);
  pinMode(ENDSTOP_X, INPUT_PULLUP); pinMode(ENDSTOP_Z, INPUT_PULLUP);

  // CONFIGURA PINOS DO CONTROLE MANUAL
  pinMode(SEL_AUTO, INPUT_PULLUP);
  pinMode(SEL_MANUAL, INPUT_PULLUP);
  pinMode(SEL_EIXO_X, INPUT_PULLUP);
  pinMode(SEL_EIXO_Z, INPUT_PULLUP);
  pinMode(SEL_RAPIDO, INPUT_PULLUP);
  pinMode(SEL_LENTO, INPUT_PULLUP);
  pinMode(BTN_AVANCAR, INPUT_PULLUP);
  pinMode(BTN_RECUAR, INPUT_PULLUP);
  pinMode(BTN_ATUADOR_AVANCAR, INPUT_PULLUP);
  pinMode(BTN_ATUADOR_RECUAR, INPUT_PULLUP);

  pinMode(ATUADOR_A, OUTPUT);
  pinMode(ATUADOR_B, OUTPUT);

  atuadorRecuar();

  digitalWrite(ENABLE_X, HIGH);
  digitalWrite(ENABLE_Z, HIGH);
  carregarPosicoes();

  Serial.println("\n🚀 ESP32 INICIADO!");
  
  // CONFIGURAR COMO ACCESS POINT
  Serial.println("Configurando Access Point...");
  Serial.print("SSID: ");
  Serial.println(ssid_ap);
  Serial.print("Senha: ");
  Serial.println(password_ap);
  
  WiFi.mode(WIFI_AP);
  WiFi.softAPConfig(ap_IP, ap_gateway, ap_subnet);
  
  if (WiFi.softAP(ssid_ap, password_ap)) {
    Serial.println("✅ Access Point criado com sucesso!");
    Serial.print("📡 IP do ESP32: ");
    Serial.println(WiFi.softAPIP());
  } else {
    Serial.println("❌ Falha ao criar o Access Point!");
  }

  server.on("/", paginaInicial);
  server.on("/led/on", ligarLED);
  server.on("/led/off", desligarLED);
  server.on("/status", statusESP);
  server.on("/gaveta/posicao", gerenciarGaveta);
  server.on("/gaveta/detalhes", gerenciarDetalhesGaveta);
  server.on("/gavetas/todas", consultarTodasGavetas);
  server.on("/gavetas/detalhes", consultarDetalhesGavetas);
  server.on("/eixos/posicao", atualizarPosicaoAtual);
  server.on("/eixos/referenciar", comandoReferenciar);
  server.on("/eixos/moverx", comandoMoverX);
  server.on("/eixos/moverz", comandoMoverZ);
  server.on("/eixos/moverxz", comandoMoverXZ);
  server.on("/eixos/status", comandoStatusEixos);
  server.on("/eixos/reset", resetarEixos);
  server.on("/eixos/operacao", comandoIniciarOperacao);
  server.on("/eixos/confirmar", comandoConfirmar);
  server.on("/eixos/cancelar", comandoCancelar);
  server.on("/eixos/atual", comandoGavetaAtual);
  server.on("/eixos/status_completo", comandoStatus);
  server.on("/eixos/status_app", comandoStatusApp);
  server.on("/modo/atual", comandoModoAtual);
  server.on("/atuador/avancar", comandoAtuadorAvancar);
  server.on("/atuador/recuar", comandoAtuadorRecuar);
  server.on("/atuador/status", comandoAtuadorStatus);
  server.on("/gaveta/reset/posicoes", resetarPosicoes);
  server.on("/gaveta/reset/detalhes", resetarDetalhes);
  server.on("/gaveta/reset", resetarGavetas);
  server.onNotFound(paginaNaoEncontrada);

  server.begin();
  Serial.println("✅ Servidor iniciado!");
  Serial.println("🌐 Conecte seu dispositivo a rede: " + String(ssid_ap));
  Serial.println("📡 Acesse: http://" + WiFi.softAPIP().toString());
  Serial.println("Sistema pronto!");
  
  atualizarStatusApp(STATUS_PRONTO);
}

//==========================
// LOOP
//==========================
void loop() {
  server.handleClient();
  
  //  PROCESSA O MODO MANUAL
  processarModoManual();
  
  //  SE ESTIVER EM MANUAL, NÃO PROCESSA A OPERAÇÃO AUTOMÁTICA
  if (!modoManual) {
    if (operacaoCancelada && operacaoEmAndamento) {
      verificarCancelamento();
    }
    
    if (operacaoEmAndamento && !operacaoCancelada) {
      executarProximaEtapa();
    }
  } else {
    // Se mudou para manual durante uma operação, cancela
    if (operacaoEmAndamento) {
      Serial.println("⚠️ Modo MANUAL ativado - Cancelando operação automática!");
      operacaoCancelada = true;
    }
  }
  
  delay(1);
}