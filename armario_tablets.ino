// ═══════════════════════════════════════════════════════════════════════
//  ARMÁRIO DE TABLETS — 4 leitores RC522 + servo + chave + 2 LEDs
//  (versão para o Wokwi)
// ═══════════════════════════════════════════════════════════════════════
//
//  O QUE ELE FAZ
//   - 3 leitores RC522 "fazem de conta" que são os TABLETS:
//       cartão no leitor = tablet no armário | cartão fora = tablet retirado
//   - 1 leitor RC522 é o do CRACHÁ do professor:
//       passa o crachá = destrava | passa de novo = trava
//   - A CHAVE (switch) faz de conta que é a PORTA:
//       ligada = porta aberta (servo gira 90°) | desligada = porta fechada (servo 0°)
//   - Se um tablet entrar/sair com a porta TRAVADA, não é registrado: vira ALARME.
//
// ───────────────────────────────────────────────────────────────────────
//  TABELA DE LIGAÇÕES  (os números são GPIO do ESP32 DevKit)
// ───────────────────────────────────────────────────────────────────────
//
//  RC522 — pinos IGUAIS nos 4 leitores (liga os 4 juntos nos mesmos pinos):
//      RC522 SCK   ->  GPIO 18
//      RC522 MOSI  ->  GPIO 23
//      RC522 MISO  ->  GPIO 19
//      RC522 RST   ->  GPIO 21
//      RC522 3.3V  ->  3V3        (NUNCA no 5V: queima o módulo)
//      RC522 GND   ->  GND
//      RC522 IRQ   ->  não liga
//
//  RC522 — pino SDA (também chamado SS): um DIFERENTE para cada leitor.
//  É ele que diz ao ESP32 com qual dos 4 leitores ele está falando:
//      Leitor do TABLET 1  (rfid1 no Wokwi)  ->  GPIO 5
//      Leitor do TABLET 2  (rfid2 no Wokwi)  ->  GPIO 16
//      Leitor do TABLET 3  (rfid3 no Wokwi)  ->  GPIO 17
//      Leitor do CRACHÁ    (rfid4 no Wokwi)  ->  GPIO 22
//
//  SERVO (a "porta"):
//      sinal (PWM, laranja/amarelo)  ->  GPIO 13
//      V+ (vermelho)                 ->  5V
//      GND (marrom/preto)            ->  GND
//
//  CHAVE (a "porta aberta/fechada"):
//      um lado     ->  GPIO 27
//      outro lado  ->  GND        (sem resistor: o código usa o pull-up interno)
//
//  LED VERDE (aceso = porta destravada):
//      GPIO 25  ->  resistor 220 Ω  ->  perna comprida (A) do LED
//      perna curta (C) do LED  ->  GND
//
//  LED VERMELHO (aceso = falta tablet; piscando = alarme):
//      GPIO 26  ->  resistor 220 Ω  ->  perna comprida (A) do LED
//      perna curta (C) do LED  ->  GND
//
// ───────────────────────────────────────────────────────────────────────
//  ATENÇÃO: esta versão é para o WOKWI. Na placa física o RC522 precisa de
//  outro jeito de ler a tag (ver a função lerTag, mais abaixo).
// ───────────────────────────────────────────────────────────────────────

#include <SPI.h>
#include <MFRC522.h>
#include <ESP32Servo.h>

// ═══════════════ QUANTIDADES ═══════════════
const uint8_t NUM_TABLETS = 3;     // quantos tablets existem (leitores 0, 1 e 2)
const uint8_t IDX_CRACHA = 3;      // o leitor número 3 (o quarto) é o do crachá
const uint8_t NUM_LEITORES = 4;    // total de leitores RC522 (3 tablets + 1 crachá)

// ═══════════════ PINOS (veja a tabela no topo) ═══════════════
const uint8_t PINO_RST = 21;       // RST dos 4 leitores (ligados juntos)
const uint8_t PINO_SERVO = 13;     // sinal do servo
const uint8_t PINO_CHAVE = 27;     // chave que representa a porta (outro lado no GND)
const uint8_t LED_DESTRAVADO = 25; // LED verde
const uint8_t LED_ALERTA = 26;     // LED vermelho
// Os pinos SCK/MISO/MOSI (18, 19, 23) estão no setup(), em SPI.begin(18, 19, 23).
// Os pinos SDA de cada leitor (5, 16, 17, 22) estão logo abaixo, na lista "leitores".

// ═══════════════ AJUSTES DO SERVO ═══════════════
const int ANGULO_FECHADA = 0;      // posição do servo com a porta fechada
const int ANGULO_ABERTA = 90;      // posição do servo com a porta aberta

// ═══════════════ TEMPOS ═══════════════
// Tempo sem ler o cartão para considerar que ele saiu do leitor (em milissegundos)
const unsigned long TIMEOUT_SEM_SINAL = 500;

// O servo anda em passos pequenos: reduz o pico de corrente
const int PASSO_GRAUS = 3;                 // anda 3° de cada vez
const unsigned long PAUSA_PASSO_MS = 15;   // espera 15 ms entre um passo e outro

// O cracha so vale de novo depois de ficar LONGE do leitor por este tempo.
// Evita que o crachá parado em cima do leitor fique destravando e travando.
const unsigned long TEMPO_PARA_REARMAR = 2500;

// ═══════════════ QUEM PODE DESTRAVAR ═══════════════
// true = qualquer cartão no leitor do crachá destrava; false = só os UIDs da lista abaixo
const bool ACEITAR_QUALQUER_TAG = true;
const char* CRACHAS_AUTORIZADOS[] = {
  "AA:BB:CC:DD",   // troque pelo UID do seu cracha
};
const uint8_t NUM_AUTORIZADOS = sizeof(CRACHAS_AUTORIZADOS) / sizeof(CRACHAS_AUTORIZADOS[0]);

// ═══════════════ CADASTRO DOS TABLETS ═══════════════
// Cada tablet tem um código e o UID do cartão que fica no leitor dele.
// A ordem importa: o 1º é o do leitor do tablet 1, o 2º do tablet 2, o 3º do tablet 3.
// No Wokwi, o UID de cada leitor é o atributo "uid" dele no diagram.json.
struct Tablet {
  const char* codigo;
  const char* uid;
};
const Tablet CADASTRO[NUM_TABLETS] = {
  {"TAB-001", "01:02:03:04"},   // leitor do tablet 1
  {"TAB-002", "11:22:33:44"},   // leitor do tablet 2
  {"TAB-003", "55:66:77:88"}    // leitor do tablet 3
};

// ═══════════════ OS 4 LEITORES RC522 ═══════════════
// O 1º número de cada linha é o pino SDA (SS) do leitor.
// O 2º (UNUSED_PIN) quer dizer "não deixe esta biblioteca mexer no RST":
// o RST é compartilhado pelos 4 e fica ligado direto (ver setup()).
MFRC522 leitores[NUM_LEITORES] = {
  MFRC522(5,  MFRC522::UNUSED_PIN),   // leitor 0 = tablet 1  (SDA no GPIO 5)
  MFRC522(16, MFRC522::UNUSED_PIN),   // leitor 1 = tablet 2  (SDA no GPIO 16)
  MFRC522(17, MFRC522::UNUSED_PIN),   // leitor 2 = tablet 3  (SDA no GPIO 17)
  MFRC522(22, MFRC522::UNUSED_PIN)    // leitor 3 = CRACHÁ    (SDA no GPIO 22)
};

Servo porta;   // o servo que faz o papel da porta

// ═══════════════ MEMÓRIA DO PROGRAMA (estado) ═══════════════
unsigned long ultimoSinal[NUM_LEITORES];   // quando cada leitor viu um cartão pela última vez
bool registrado[NUM_TABLETS];   // inventário oficial: o tablet está no armário?
bool violacao[NUM_TABLETS];     // o tablet mudou com a porta travada (alarme)?
String uidSlot[NUM_TABLETS];    // último UID visto em cada slot
int ultimaContagem = -1;        // última contagem mostrada (para só imprimir quando mudar)

bool destravada = false;        // a fechadura está liberada (crachá passou)?
bool portaAberta = false;       // o servo está na posição de porta aberta?
bool chaveAnterior = false;     // estado da chave na leitura anterior
bool prontoParaAcionar = false; // um cracha ja no leitor ao ligar nao aciona
int anguloAtual = ANGULO_FECHADA; // posição atual do servo

// ═══════════════ FUNÇÕES DE APOIO ═══════════════

// Transforma o UID lido (bytes) em texto, no formato AA:BB:CC:DD
String uidParaTexto(MFRC522::Uid &u) {
  String s = "";
  for (byte i = 0; i < u.size; i++) {
    if (i > 0) s += ":";                          // separador entre os bytes
    if (u.uidByte[i] < 0x10) s += "0";            // completa com zero à esquerda
    s += String(u.uidByte[i], HEX);
  }
  s.toUpperCase();
  return s;
}

// Dado um UID, devolve o código do tablet (TAB-001...) ou "DESCONHECIDO(...)"
String nomeDoUid(const String &uid) {
  for (uint8_t i = 0; i < NUM_TABLETS; i++) {
    if (uid.equalsIgnoreCase(CADASTRO[i].uid)) return String(CADASTRO[i].codigo);
  }
  if (uid.length() > 0) return String("DESCONHECIDO(") + uid + ")";
  return String("SEM-LEITURA");
}

// O crachá lido pode destravar? (aceita qualquer um, ou só os da lista)
bool autorizado(const String &uid) {
  if (ACEITAR_QUALQUER_TAG) return true;
  for (uint8_t i = 0; i < NUM_AUTORIZADOS; i++) {
    if (uid.equalsIgnoreCase(CRACHAS_AUTORIZADOS[i])) return true;
  }
  return false;
}

// Pergunta a UM leitor se há um cartão em cima dele.
// Devolve true se o cartão respondeu; o "uid" só é preenchido se deu para ler.
//
// Presenca = WakeupA responde (sem HaltA, por causa do simulador).
// NO WOKWI não pode mandar "parar" (HaltA) depois de ler: o simulador deixa de
// responder. Na PLACA FÍSICA é o contrário: precisa do HaltA, senão uma tag
// parada no leitor só é vista uma vez.
bool lerTag(MFRC522 &leitor, String &uid) {
  byte atqa[2];
  byte tam = sizeof(atqa);
  MFRC522::StatusCode st = leitor.PICC_WakeupA(atqa, &tam);   // "tem alguém aí?"
  if (st != MFRC522::STATUS_OK && st != MFRC522::STATUS_COLLISION) {
    return false;                                             // ninguém respondeu
  }
  if (leitor.PICC_ReadCardSerial()) {                         // tenta ler o UID
    uid = uidParaTexto(leitor.uid);
  }
  return true;
}

// Mostra no Serial quais tablets estão no armário e quais estão fora
void imprimirInventario() {
  Serial.println("--- Inventario ---");
  for (uint8_t i = 0; i < NUM_TABLETS; i++) {
    Serial.print("Slot ");
    Serial.print(i + 1);
    Serial.print(": ");
    Serial.print(nomeDoUid(uidSlot[i]));
    Serial.println(registrado[i] ? " - NO ARMARIO" : " - FORA");
  }
  Serial.println("------------------");
}

// Move o servo aos poucos. O tempo parado aqui nao conta como "sem sinal".
void moverSuave(int destino) {
  unsigned long inicio = millis();
  while (anguloAtual != destino) {
    if (destino > anguloAtual) {
      anguloAtual = min(anguloAtual + PASSO_GRAUS, destino);   // sobe de 3° em 3°
    } else {
      anguloAtual = max(anguloAtual - PASSO_GRAUS, destino);   // desce de 3° em 3°
    }
    porta.write(anguloAtual);
    delay(PAUSA_PASSO_MS);
  }
  // Enquanto o servo anda, o programa fica parado e não lê os cartões.
  // Somar o tempo gasto evita que isso pareça "o cartão sumiu".
  unsigned long gasto = millis() - inicio;
  for (uint8_t i = 0; i < NUM_LEITORES; i++) {
    if (ultimoSinal[i] != 0) ultimoSinal[i] += gasto;
  }
}

// ═══════════════ SETUP: roda uma vez, quando a placa liga ═══════════════
void setup() {
  Serial.begin(115200);

  // Pinos de saída (LEDs) e entrada (chave, com resistor interno ligado ao 3,3 V)
  pinMode(LED_DESTRAVADO, OUTPUT);
  pinMode(LED_ALERTA, OUTPUT);
  pinMode(PINO_CHAVE, INPUT_PULLUP);   // chave ligada = pino em LOW (ligada ao GND)

  // RST dos leitores mantido em nível alto = leitores ligados
  pinMode(PINO_RST, OUTPUT);
  digitalWrite(PINO_RST, HIGH);

  // Barramento SPI dos leitores: SCK = 18, MISO = 19, MOSI = 23
  SPI.begin(18, 19, 23);

  // Liga cada um dos 4 leitores e zera o "último sinal" deles
  for (uint8_t i = 0; i < NUM_LEITORES; i++) {
    leitores[i].PCD_Init();
    ultimoSinal[i] = 0;
  }

  // Começa com todos os tablets como "fora" até o primeiro cartão ser lido
  for (uint8_t i = 0; i < NUM_TABLETS; i++) {
    registrado[i] = false;
    violacao[i] = false;
    uidSlot[i] = "";
  }

  // Liga o servo e coloca na posição de porta fechada
  porta.attach(PINO_SERVO, 500, 2400);
  porta.write(ANGULO_FECHADA);

  Serial.println("Armario de tablets iniciado. TRAVADO.");
}

// ═══════════════ TABLETS: lê os 3 leitores dos tablets ═══════════════
void atualizarTablets() {
  unsigned long agora = millis();
  bool liberada = destravada;   // só registra retirada/devolução se a porta foi destravada
  bool alarme = false;          // algum tablet mexeu com a porta travada?
  int contagem = 0;             // quantos tablets estão no armário agora

  for (uint8_t i = 0; i < NUM_TABLETS; i++) {
    // 1) Pergunta ao leitor do tablet i se há cartão
    String uid = "";
    if (lerTag(leitores[i], uid)) {
      ultimoSinal[i] = agora;
      if (uid.length() > 0) uidSlot[i] = uid;
    }

    // 2) O tablet está fisicamente lá? (viu o cartão há menos de 500 ms)
    bool fisico = ultimoSinal[i] != 0 &&
                  (agora - ultimoSinal[i]) < TIMEOUT_SEM_SINAL;

    // 3) Mudou em relação ao que está registrado?
    if (fisico != registrado[i]) {
      if (liberada) {
        // Porta liberada: registra a movimentacao
        registrado[i] = fisico;
        violacao[i] = false;
        Serial.print("Slot ");
        Serial.print(i + 1);
        Serial.print(": ");
        Serial.print(nomeDoUid(uidSlot[i]));
        Serial.println(fisico ? " DEVOLVIDO" : " RETIRADO");

        // Avisa se o cartão no slot não é o do tablet cadastrado para ele
        if (fisico && !uidSlot[i].equalsIgnoreCase(CADASTRO[i].uid)) {
          Serial.print("  Aviso: este slot e do ");
          Serial.println(CADASTRO[i].codigo);
        }
      } else if (!violacao[i]) {
        // Porta travada: nao registra, dispara alarme
        violacao[i] = true;
        Serial.print("ALERTA! Slot ");
        Serial.print(i + 1);
        Serial.print(" (");
        Serial.print(nomeDoUid(uidSlot[i]));
        Serial.println(") movimentado com a porta TRAVADA");
      }
    } else if (violacao[i]) {
      // Voltou ao estado registrado: o alarme deste slot termina
      violacao[i] = false;
      Serial.print("Slot ");
      Serial.print(i + 1);
      Serial.println(": alarme encerrado");
    }

    if (violacao[i]) alarme = true;
    if (registrado[i]) contagem++;
  }

  // Mostra a contagem só quando ela muda
  if (contagem != ultimaContagem) {
    ultimaContagem = contagem;
    Serial.print("Tablets no armario: ");
    Serial.print(contagem);
    Serial.print("/");
    Serial.println(NUM_TABLETS);
  }

  // LED vermelho: pisca no alarme; senão fica aceso se faltar algum tablet
  if (alarme) {
    digitalWrite(LED_ALERTA, (millis() / 150) % 2);   // pisca a cada 150 ms
  } else {
    digitalWrite(LED_ALERTA, contagem < NUM_TABLETS ? HIGH : LOW);
  }
}

// ═══════════════ CRACHÁ: decide o que fazer quando um crachá é aproximado ═══════════════
// Chamada UMA vez por aproximacao
void tratarCracha(const String &uid) {
  Serial.print("Cracha lido, UID ");
  Serial.println(uid);

  // Crachá sem permissão: não faz nada
  if (!autorizado(uid)) {
    Serial.println("  -> NEGADO: cracha nao autorizado");
    return;
  }

  // Não deixa travar com a porta aberta
  if (destravada && portaAberta) {
    Serial.println("  -> Feche a porta antes de travar");
    return;
  }

  // Inverte: se estava travada, destrava; se estava destravada, trava
  destravada = !destravada;
  if (destravada) {
    Serial.println("  -> PORTA DESTRAVADA");
  } else {
    Serial.println("  -> PORTA TRAVADA");
    imprimirInventario();   // ao travar, mostra quem está no armário e quem está fora
  }
}

// ═══════════════ PORTA: leitor do crachá + chave + servo + LED verde ═══════════════
void atualizarPorta() {
  unsigned long agora = millis();

  // 1) Leitor do crachá
  String uid = "";
  if (lerTag(leitores[IDX_CRACHA], uid)) {
    ultimoSinal[IDX_CRACHA] = agora;
    // So aciona quando o UID foi lido
    if (prontoParaAcionar && uid.length() > 0) {
      prontoParaAcionar = false;     // gasta a "permissão": só vale uma vez por aproximação
      tratarCracha(uid);
    }
  } else if (!prontoParaAcionar &&
             (agora - ultimoSinal[IDX_CRACHA]) > TEMPO_PARA_REARMAR) {
    // Crachá ficou longe do leitor por tempo suficiente: a próxima aproximação vale
    prontoParaAcionar = true;
    Serial.println("Pronto: aproxime o cracha.");
  }

  // 2) Chave que representa a porta (ligada = pino em LOW)
  bool chaveLigada = digitalRead(PINO_CHAVE) == LOW;

  // Chave ligou: tenta abrir a porta
  if (chaveLigada && !portaAberta) {
    if (destravada) {
      moverSuave(ANGULO_ABERTA);     // servo vai a 90°
      portaAberta = true;
      Serial.println("Porta ABERTA");
    } else if (!chaveAnterior) {
      Serial.println("Porta travada: acesso negado (passe o cracha)");
    }
  }

  // Chave desligou: fecha a porta
  if (!chaveLigada && portaAberta) {
    moverSuave(ANGULO_FECHADA);      // servo volta a 0°
    portaAberta = false;
    Serial.println("Porta FECHADA (passe o cracha para travar)");
  }

  // 3) LED verde: aceso enquanto estiver destravada
  digitalWrite(LED_DESTRAVADO, destravada ? HIGH : LOW);
  chaveAnterior = chaveLigada;
}

// ═══════════════ LOOP: repete para sempre ═══════════════
void loop() {
  atualizarTablets();   // confere os 3 tablets
  atualizarPorta();     // confere o crachá, a chave e o servo
  delay(20);
}
