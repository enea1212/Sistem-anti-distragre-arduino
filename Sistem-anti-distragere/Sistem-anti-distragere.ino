#include <Wire.h>
#include <EEPROM.h>
#include <hd44780.h>
#include <hd44780ioClass/hd44780_I2Cexp.h>

// definire pini folositi de pe placa
#define PIN_FSR        A0 // pin senzor de presiune 
#define PIN_LED_ROSU   4    
#define PIN_LED_VERDE  5    
#define PIN_BUZZER     6  
#define PIN_BUTON      7    

hd44780_I2Cexp lcd;

//constante de configurare 
// pt senzorul de presiune
const int PRAG_TELEFON_PUS = 15;   // Val minima filtrata peste care zicem ca telefonul e pus
const float FACTOR_CALIBRARE = 1.0;

// duratele si modul pomodoro
const bool MOD_TEST = true; //cand MOD_TEST = true, 1 unitate = 1 secunda (pt demo), pt utilizare reala se schimba in "false" adica 1 unitate = 1 minut = 60.000 ms
const unsigned long UNITATE_MS = MOD_TEST ? 1000UL : 60000UL;

const byte NR_OPTIUNI = 5; //nr total de optiuni din meniu
const byte DURATE_OPTIUNI[NR_OPTIUNI] = {15, 25, 45, 60, 0}; //lista de durate pe care le putem selecta prin apasarai scurte de buton, 0 este mod pomodoro
const byte POMO_LUCRU = 25; //durata intervalului de studiu in mod pomodoro
const byte POMO_PAUZA_SCURTA = 5; //durata pauzei intre 2 intervale consecutive de studiu
const byte POMO_PAUZA_LUNGA = 15; //durata pauzei lungi, se activeaza dupa 4 cicluri complete de studiu
const byte POMO_CICLURI_PANA_LA_PAUZA_LUNGA = 4; //nr de cicluri dupa care se ia pauza lunga

// pt buton
const unsigned long DEBOUNCE_MS = 30; //ignora vibratiile mecanice la apasare
const unsigned long PRAG_APASARE_LUNGA_MS = 1000; // 1s: iesire din meniul de statistici
const unsigned long PRAG_APASARE_FOARTE_LUNGA_MS = 3000; // 3s: intrare statistici / abandon / reset

// alarma cand ridicam telefonul
const unsigned long TIMP_GRATIE_MS = 3000; // primele 3s: doar numaratoare pe ecran, fara sunet
const unsigned long ALARMA_FAZA1_MS = 5000; // urmatoarele 5s: bip rar (1 pe secunda)
const unsigned long ALARMA_FAZA2_MS = 10000; // pana la 10s: bip rapid (la 300 ms), apoi ton continuu

// memoria eeprom
const uint16_t SEMNATURA_EEPROM = 0x5A17;   // val aleasa aleator: verifica daca memoria a fost initializata la pornire
const int ADRESA_EEPROM = 0; // adresa de start in mem (1024 octeti, 0...1023), salvam de la primul octet

//tipuri de date si variabile de stare
enum EvenimentButon { EV_NIMIC, EV_SCURT, EV_LUNG, EV_FOARTE_LUNG };

enum FazaCronometru { FAZA_INACTIVA, FAZA_LUCRU, FAZA_PAUZA, FAZA_TERMINATA }; // fazele interne ale cronometrului

// starile sistemului
enum StareSistem {
  STARE_ASTEPT_TELEFON, // telefonul nu este pus, asteptam asezarea 
  STARE_ASTEPT_START, // telefon pus pe platforma, asteptam apasarea butonului pt start
  STARE_LUCRU_ACTIV, // sesiune in desfasurare, telefonul sta pe senzor
  STARE_ALARMA, // telefon ridicat in timpul sesiunii (gratie + alarma progresiva)
  STARE_SESIUNE_GATA, // timpul a expirat cu succes, telefonul poate fi luat
  STARE_PAUZA_POMODORO // pauza intre ciclurile Pomodoro (telefonul poate fi luat)
};

//statisticile sunt grupate intr-un singur set de date
struct Statistici {
  uint16_t semn; //confirmare ca memoria a fost initializata
  uint16_t terminate; // sesiuni de lucru duse pana la capat
  uint16_t abandonate; // sesiuni oprite fortat (apasare 3s)
  uint16_t ridicari; // ridicari ale telefonului care au depasit timpul de gratie
  uint32_t secundeStudiu; // timp total acumulat cu telefonul pe senzor
};

// variabile senzor
int valoareZero = 0; // tara senzorului masurata la pornire
float greutateFiltrata = 0; // valoarea netezita cu filtru trece-jos

// variabile buton
bool ultimaCitireButon = false; // citire nefiltrata a pinului butonului
bool butonStabil = false; // starea butonului dupa apasare, true = apasat, false = eliberat
unsigned long momentSchimbareButon = 0; // momentul cand semnalul s-a schimbat ultima data, ne trebuie pt a masura secundele de debounce 
unsigned long butonApasatDeLa = 0; // momentul cand butonul a fost apasat stabil, ne trebuie pt a calcula cat timp am tinut apasat
bool eveniment3sDejaTrimis = false; // devine true dupa ce comanda de 3s s-a executat

// variabile sesiune si cronometru
FazaCronometru faza = FAZA_INACTIVA; // faza cronometrului, la pornire sta inactiv
StareSistem stareAnterioara = (StareSistem)-1; // fortam desenarea initiala a ecranului
byte optiuneDurata = 1; // optiunea aleasa din vector (0=15, 1=25, 2=45, 3=60, 4=pomodoro) implicit= index 1 (25 min/sec)
bool modPomodoro = false; // arata daca sesiunea curenta este in mod pomodoro
byte cicluPomodoro = 0; // numara cate sesiuni s-au terminat in faza pomodoro
bool estePauzaLunga = false; // stabileste ce tip de pauza urmeaza in mod pomodoro

unsigned long durataFazaMs = 0; // durata totala a fazei curente, pt bara de progres
unsigned long timpRamasMs = 0; // cate ms au mai ramas pana la terminarea fazei curente
unsigned long ultimulMillis = 0; // salveaza val lui millis() de la pasul anterior
long ultimaSecundaAfisata = -1; // retine ultima secunda afisata ca sa rescriem timer-ul odata pe secunda sa nu palpie ecranul
unsigned long studiuNesalvatMs = 0; // retine ms de studiu cat telefonul este pe senzor pt statistici

// variabile alarma
unsigned long momentRidicareTelefon = 0; // momentul cand telefonul a fost ridicat, pentru a putea numara timpul de gratie
int ultimaSecundaGratie = -1; // ultima secunda la numaratoare de gratie, cand este 0 porneste alarma
long ultimulPasAlarma = -1; // tine ultimul bip de la alarma ca sa sune o singura data pe interval

Statistici stat; //instanta structurii

// gestionare statistici in eeprom
void salveazaStatistici() {
  EEPROM.put(ADRESA_EEPROM, stat); // scrie doar octetii care s-au modificat (protejeaza memoria)
}

void resetStatistici() {
  stat = {SEMNATURA_EEPROM, 0, 0, 0, 0};
  salveazaStatistici();
}

void incarcaStatistici() {
  EEPROM.get(ADRESA_EEPROM, stat);
  if (stat.semn != SEMNATURA_EEPROM) {
    resetStatistici(); // prima pornire a placii: initializam memoria cu 0
  }
}

void acumuleazaTimpStudiu() {
  stat.secundeStudiu += studiuNesalvatMs / 1000;
  studiuNesalvatMs %= 1000;
}


//citire senzor si buton
// media aritmetica a mai multor citiri pentru a elimina zgomotul electric
int citesteMedieADC(int numarEsantioane) {
  long suma = 0;
  for (int i = 0; i < numarEsantioane; i++) {
    suma += analogRead(PIN_FSR);
    delay(2);
  }
  return suma / numarEsantioane;
}

// calculeaza greutatea curenta pe platforma, calibrata si filtrata
float citesteGreutateFiltrata() {
  int citireBruta = citesteMedieADC(15) - valoareZero;
  if (citireBruta < 0) citireBruta = 0;

  float valoareCurenta = (float)citireBruta / FACTOR_CALIBRARE;

  // filtru: 70% valoarea veche + 30% citirea noua (previne fluctuatiile bruste)
  greutateFiltrata = 0.70 * greutateFiltrata + 0.30 * valoareCurenta;
  if (greutateFiltrata < 1.5) greutateFiltrata = 0;

  return greutateFiltrata;
}

// citeste butonul cu debounce software si clasifica apasarea (scurta / 1s / 3s)
EvenimentButon citesteButon() {
  bool citire = (digitalRead(PIN_BUTON) == LOW); // LOW = apasat (datorita INPUT_PULLUP)
  unsigned long acum = millis();

  if (citire != ultimaCitireButon) {
    ultimaCitireButon = citire;
    momentSchimbareButon = acum;
  }

  // validam starea butonului doar dupa ce a ramas stabila 30 ms
  if (acum - momentSchimbareButon >= DEBOUNCE_MS && citire != butonStabil) {
    butonStabil = citire;
    if (butonStabil) {
      butonApasatDeLa = acum;
      eveniment3sDejaTrimis = false;
    } else if (!eveniment3sDejaTrimis) {
      unsigned long durataApasare = acum - butonApasatDeLa;
      return (durataApasare >= PRAG_APASARE_LUNGA_MS) ? EV_LUNG : EV_SCURT;
    }
  }

  // evenimentul de 3 secunde se declanseaza imediat ce pragul este atins (fara a astepta eliberarea)
  if (butonStabil && !eveniment3sDejaTrimis && (acum - butonApasatDeLa >= PRAG_APASARE_FOARTE_LUNGA_MS)) {
    eveniment3sDejaTrimis = true;
    return EV_FOARTE_LUNG;
  }

  return EV_NIMIC;
}

// afiseaza un text pe randul 0 sau 1 si umple restul pana la 16 caractere cu spatii
void scrieRandLCD(int rand, const char* text) {
  char linie[17];
  snprintf(linie, sizeof(linie), "%-16s", text);
  lcd.setCursor(0, rand);
  lcd.print(linie);
}

// defineste 6 caractere grafice custom (0..5 coloane pline) pentru bara de progres
void initializeazaCaractereBara() {
  for (byte i = 0; i <= 5; i++) {
    byte modelLinie = (0x1F << (5 - i)) & 0x1F;
    byte caracter[8];
    for (byte r = 0; r < 8; r++) {
      caracter[r] = modelLinie;
    }
    lcd.createChar(i, caracter);
  }
}

// deseneaza pe randul 0 timpul ramas "MM:SS " urmat de bara de progres (10 celule = 50 pixeli)
void afiseazaTimerSiBaraProgres() {
  unsigned long secundeRamase = (timpRamasMs + 999) / 1000;
  char timpText[8];
  snprintf(timpText, sizeof(timpText), "%02lu:%02lu ", (secundeRamase / 60) % 100, secundeRamase % 60);
  lcd.setCursor(0, 0);
  lcd.print(timpText);

  unsigned long timpTrecut = durataFazaMs - timpRamasMs;
  int pixeliPlini = (durataFazaMs > 0) ? (int)(timpTrecut * 50UL / durataFazaMs) : 50;

  for (int celula = 0; celula < 10; celula++) {
    int pixeliCelula = constrain(pixeliPlini - celula * 5, 0, 5);
    lcd.write((uint8_t)pixeliCelula);
  }
}

void opresteBuzzer() {
  noTone(PIN_BUZZER);
  digitalWrite(PIN_BUZZER, HIGH); // blocheaza tranzistorul modulului (activ pe LOW)
}

void emiteBipFinal() {
  for (int i = 0; i < 3; i++) {
    tone(PIN_BUZZER, 1000);
    delay(150);
    opresteBuzzer();
    delay(100);
  }
}

void afiseazaMesajTemporar(const char* rand0, const char* rand1, unsigned long durataMs) {
  scrieRandLCD(0, rand0);
  scrieRandLCD(1, rand1);
  delay(durataMs);
  ultimulMillis = millis(); // ignoram intarzierea mesajului in calculul cronometrului
}

void afiseazaPaginaStatistici(byte pagina) {
  char r0[17], r1[17];
  if (pagina == 0) {
    snprintf(r0, sizeof(r0), "Terminate: %u", (unsigned)stat.terminate);
    snprintf(r1, sizeof(r1), "Abandonate: %u", (unsigned)stat.abandonate);
  } else if (pagina == 1) {
    unsigned long minuteTotale = stat.secundeStudiu / 60;
    snprintf(r0, sizeof(r0), "Ridicari: %u", (unsigned)stat.ridicari);
    snprintf(r1, sizeof(r1), "Studiu: %luh%02lum", minuteTotale / 60, minuteTotale % 60);
  } else {
    snprintf(r0, sizeof(r0), "Reset statistici");
    snprintf(r1, sizeof(r1), "tine apasat 3s");
  }
  scrieRandLCD(0, r0);
  scrieRandLCD(1, r1);
}

// meniu interactiv: apasare scurta = pagina urmatoare, 1s = iesire, 3s pe pagina 3 = reset
void ruleazaMeniuStatistici() {
  scrieRandLCD(0, "Statistici");
  scrieRandLCD(1, "Elibereaza buton");
  while (digitalRead(PIN_BUTON) == LOW) delay(10);
  delay(50);

  byte pagina = 0;
  bool necesitaRedesare = true;

  while (true) {
    if (necesitaRedesare) {
      afiseazaPaginaStatistici(pagina);
      necesitaRedesare = false;
    }

    EvenimentButon ev = citesteButon();
    if (ev == EV_SCURT) {
      pagina = (pagina + 1) % 3;
      necesitaRedesare = true;
    } else if (ev == EV_LUNG) {
      return;
    } else if (ev == EV_FOARTE_LUNG) {
      if (pagina == 2) {
        resetStatistici();
        scrieRandLCD(0, "Statistici");
        scrieRandLCD(1, "resetate!");
        delay(1500);
        necesitaRedesare = true;
      } else {
        return;
      }
    }
    delay(20);
  }
}

//sesiuni 
void pornesteFaza(FazaCronometru fazaNoua, byte unitati) {
  faza = fazaNoua;
  durataFazaMs = (unsigned long)unitati * UNITATE_MS;
  timpRamasMs = durataFazaMs;
  ultimaSecundaAfisata = -1;
  stareAnterioara = (StareSistem)-1;
}

void pornesteSesiune() {
  modPomodoro = (DURATE_OPTIUNI[optiuneDurata] == 0);
  cicluPomodoro = 0;
  pornesteFaza(FAZA_LUCRU, modPomodoro ? POMO_LUCRU : DURATE_OPTIUNI[optiuneDurata]);
}

void finalizeazaIntervalLucru() {
  acumuleazaTimpStudiu();
  stat.terminate++;
  salveazaStatistici();

  if (modPomodoro) {
    cicluPomodoro++;
    estePauzaLunga = (cicluPomodoro % POMO_CICLURI_PANA_LA_PAUZA_LUNGA == 0);
    pornesteFaza(FAZA_PAUZA, estePauzaLunga ? POMO_PAUZA_LUNGA : POMO_PAUZA_SCURTA);
  } else {
    faza = FAZA_TERMINATA;
    stareAnterioara = (StareSistem)-1;
  }
  emiteBipFinal();
}

void abandoneazaSesiune() {
  opresteBuzzer();
  acumuleazaTimpStudiu();
  stat.abandonate++;
  salveazaStatistici();
  faza = FAZA_INACTIVA;
  stareAnterioara = (StareSistem)-1;
  tone(PIN_BUZZER, 150, 600);
  afiseazaMesajTemporar("Sesiune", "abandonata", 1500);
}

// gestioneaza tranzitiile cronometrului in functie de telefon si buton
void actualizeazaCronometru(bool telefonPrezent, EvenimentButon ev, unsigned long timpTrecutMs) {
  switch (faza) {
    case FAZA_INACTIVA:
      if (telefonPrezent) {
        // telefon pus + buton apasat = pornire sesiune
        if (butonStabil && !eveniment3sDejaTrimis) {
          eveniment3sDejaTrimis = true; // previne abandonul imediat daca utilizatorul tine apasat
          pornesteSesiune();
        }
      } else if (ev == EV_SCURT) {
        // telefon lipsa + apasare scurta = schimbam durata sesiunii
        optiuneDurata = (optiuneDurata + 1) % NR_OPTIUNI;
        stareAnterioara = (StareSistem)-1;
      } else if (ev == EV_FOARTE_LUNG) {
        // telefon lipsa + apasare 3s = deschidem statisticile
        ruleazaMeniuStatistici();
        lcd.clear();
        stareAnterioara = (StareSistem)-1;
        ultimulMillis = millis();
      }
      break;

    case FAZA_LUCRU:
      if (ev == EV_FOARTE_LUNG) {
        abandoneazaSesiune();
        return;
      }
      // timpul scade doar cat timp telefonul ramane pe senzor
      if (telefonPrezent) {
        unsigned long dt = min(timpTrecutMs, timpRamasMs);
        timpRamasMs -= dt;
        studiuNesalvatMs += dt;
        if (timpRamasMs == 0) {
          finalizeazaIntervalLucru();
        }
      }
      break;

    case FAZA_PAUZA:
      if (ev == EV_FOARTE_LUNG) {
        faza = FAZA_INACTIVA;
        stareAnterioara = (StareSistem)-1;
        afiseazaMesajTemporar("Pomodoro", "oprit", 1500);
        return;
      }
      // in pauza cronometrul merge chiar daca telefonul este ridicat
      timpRamasMs = (timpTrecutMs < timpRamasMs) ? (timpRamasMs - timpTrecutMs) : 0;
      if (timpRamasMs == 0) {
        pornesteFaza(FAZA_LUCRU, POMO_LUCRU);
        emiteBipFinal();
      }
      break;

    case FAZA_TERMINATA:
      // cand utilizatorul ridica telefonul dupa finalizarea sesiunii, resetam sistemul
      if (!telefonPrezent) {
        faza = FAZA_INACTIVA;
      }
      break;
  }
}

// combina faza cronometrului si prezenta telefonului intr-o singura stare
StareSistem determinaStareSistem(bool telefonPrezent) {
  if (faza == FAZA_INACTIVA)  return telefonPrezent ? STARE_ASTEPT_START : STARE_ASTEPT_TELEFON;
  if (faza == FAZA_LUCRU)     return telefonPrezent ? STARE_LUCRU_ACTIV  : STARE_ALARMA;
  if (faza == FAZA_TERMINATA) return STARE_SESIUNE_GATA;
  return STARE_PAUZA_POMODORO;
}

// gestioneaza timpul de gratie de 3s si cele 3 trepte de intensitate ale alarmei
void gestioneazaAlarmaProgresiva(unsigned long acum) {
  unsigned long timpDeLaRidicare = acum - momentRidicareTelefon;

  // etapa 0: Timp de gratie (3, 2, 1 secunde fara sunet)
  if (timpDeLaRidicare < TIMP_GRATIE_MS) {
    int secundeRamase = (int)((TIMP_GRATIE_MS - timpDeLaRidicare + 999) / 1000);
    if (secundeRamase != ultimaSecundaGratie) {
      ultimaSecundaGratie = secundeRamase;
      char mesaj[17];
      snprintf(mesaj, sizeof(mesaj), "Pune-l la loc %d", secundeRamase);
      scrieRandLCD(1, mesaj);
    }
    return;
  }

  // gratia a expirat = inregistram abaterea in statistici o singura data
  if (ultimaSecundaGratie != 0) {
    ultimaSecundaGratie = 0;
    scrieRandLCD(1, "PUNE-L LA LOC!");
    stat.ridicari++;
    salveazaStatistici();
  }

  unsigned long timpAlarma = timpDeLaRidicare - TIMP_GRATIE_MS;

 if (timpAlarma < ALARMA_FAZA1_MS) {
    // treapta 1 (0..5s): primele 150 ms suna, restul pana la 1000 ms sta oprit (HIGH)
    if ((timpAlarma % 1000) < 150) {
      tone(PIN_BUZZER, 250);
    } else {
      opresteBuzzer();
    }
  } else if (timpAlarma < ALARMA_FAZA2_MS) {
    // treapta 2 (5..10s): primele 150 ms suna, urmatoarele 150 ms sta oprit (HIGH)
    if (((timpAlarma - ALARMA_FAZA1_MS) % 300) < 150) {
      tone(PIN_BUZZER, 250);
    } else {
      opresteBuzzer();
    }
  } else {
    // treapta 3 (>10s): sunet continuu + clipire rapida a LED-ului rosu
    if (ultimulPasAlarma != -2) {
      ultimulPasAlarma = -2;
      tone(PIN_BUZZER, 250);
    }
    digitalWrite(PIN_LED_ROSU, ((timpAlarma / 200) % 2 == 0) ? HIGH : LOW);
  }
}

// actualizeaza ecranul LCD, LED-urile si sunetul la schimbarea starii sau a secundei
void actualizeazaIesiri(StareSistem stare, unsigned long acum) {
  if (stare != stareAnterioara) {
    stareAnterioara = stare;
    ultimaSecundaAfisata = -1;

    // randul 0 in asteptare: afiseaza durata selectata
    if (stare == STARE_ASTEPT_TELEFON || stare == STARE_ASTEPT_START) {
      char buf[17];
      if (DURATE_OPTIUNI[optiuneDurata] == 0) {
        snprintf(buf, sizeof(buf), "Mod: Pomodoro");
      } else {
        snprintf(buf, sizeof(buf), "Durata: %u %s", DURATE_OPTIUNI[optiuneDurata], MOD_TEST ? "sec" : "min");
      }
      scrieRandLCD(0, buf);
    }

    switch (stare) {
      case STARE_ASTEPT_TELEFON:
        scrieRandLCD(1, "Pune telefonul!");
        digitalWrite(PIN_LED_ROSU, HIGH);
        digitalWrite(PIN_LED_VERDE, LOW);
        opresteBuzzer();
        break;

      case STARE_ASTEPT_START:
        scrieRandLCD(1, "Apasa START");
        digitalWrite(PIN_LED_ROSU, LOW);
        digitalWrite(PIN_LED_VERDE, HIGH);
        opresteBuzzer();
        break;

      case STARE_LUCRU_ACTIV:
        if (modPomodoro) {
          char buf[17];
          snprintf(buf, sizeof(buf), "Lucru %u/%u",
                   (unsigned)(cicluPomodoro % POMO_CICLURI_PANA_LA_PAUZA_LUNGA + 1),
                   (unsigned)POMO_CICLURI_PANA_LA_PAUZA_LUNGA);
          scrieRandLCD(1, buf);
        } else {
          scrieRandLCD(1, "Sesiune activa");
        }
        digitalWrite(PIN_LED_ROSU, LOW);
        digitalWrite(PIN_LED_VERDE, HIGH);
        opresteBuzzer();
        break;

      case STARE_ALARMA:
        momentRidicareTelefon = acum;
        ultimaSecundaGratie = -1;
        ultimulPasAlarma = -1;
        digitalWrite(PIN_LED_ROSU, HIGH);
        digitalWrite(PIN_LED_VERDE, LOW);
        opresteBuzzer();
        break;

      case STARE_SESIUNE_GATA:
        scrieRandLCD(0, "Sesiune gata!");
        scrieRandLCD(1, "Poti lua telef.");
        digitalWrite(PIN_LED_ROSU, LOW);
        digitalWrite(PIN_LED_VERDE, HIGH);
        opresteBuzzer();
        break;

      case STARE_PAUZA_POMODORO:
        scrieRandLCD(1, estePauzaLunga ? "Pauza lunga" : "Pauza");
        digitalWrite(PIN_LED_ROSU, LOW);
        digitalWrite(PIN_LED_VERDE, LOW);
        opresteBuzzer();
        break;
    }
  }

  // actualizare timer si bara de progres o data pe secunda
  if (faza == FAZA_LUCRU || faza == FAZA_PAUZA) {
    long secundaCurenta = (timpRamasMs + 999) / 1000;
    if (secundaCurenta != ultimaSecundaAfisata) {
      ultimaSecundaAfisata = secundaCurenta;
      afiseazaTimerSiBaraProgres();
    }
  }

  if (stare == STARE_ALARMA) {
    gestioneazaAlarmaProgresiva(acum);
  }

  // in ultima unitate de timp (ultimul minut / ultima secunda), LED-ul verde clipeste
  if (stare == STARE_LUCRU_ACTIV && timpRamasMs <= UNITATE_MS) {
    digitalWrite(PIN_LED_VERDE, (acum / 500) % 2);
  }
}


// loop si setup
void setup() {
  Serial.begin(9600);

  pinMode(PIN_LED_ROSU, OUTPUT);
  pinMode(PIN_LED_VERDE, OUTPUT);
  pinMode(PIN_BUZZER, OUTPUT);
  digitalWrite(PIN_BUZZER, LOW);
  pinMode(PIN_BUTON, INPUT_PULLUP);

  lcd.begin(16, 2);
  initializeazaCaractereBara();
  incarcaStatistici();

  // daca butonul este tinut apasat la alimentarea placii, intram direct in statistici
  if (digitalRead(PIN_BUTON) == LOW) {
    ruleazaMeniuStatistici();
  }

  // calibrarea initiala a senzorului de presiune
  lcd.clear();
  lcd.print("Calibrare...");
  lcd.setCursor(0, 1);
  lcd.print("Nu atinge!");
  delay(2000);
  valoareZero = citesteMedieADC(50);

  lcd.clear();
  ultimulMillis = millis();
}

void loop() {
  unsigned long acum = millis();
  unsigned long timpTrecutMs = acum - ultimulMillis;
  ultimulMillis = acum;

  // 1. citim intrarile (senzorul de presiune si butonul)
  float greutate = citesteGreutateFiltrata();
  Serial.println(greutate);
  bool telefonPrezent = (greutate >= PRAG_TELEFON_PUS);
  EvenimentButon evenimentButon = citesteButon();

  // 2. actualizam logica cronometrului si stabilim starea curenta
  actualizeazaCronometru(telefonPrezent, evenimentButon, timpTrecutMs);
  StareSistem stareCurenta = determinaStareSistem(telefonPrezent);

  // 3. actualizam afisajul lcd, led-urile si alarma
  actualizeazaIesiri(stareCurenta, acum);

  delay(50);
}