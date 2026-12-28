# MMDVMHost en ESP32-S3

Radio digital de red en una placa ESP32-S3 de pocos euros, manejada desde el navegador del móvil. Sin ordenador, sin Raspberry Pi y sin instalar ninguna aplicación.

Se puede usar de dos maneras:

- **Sin módem: radio de red.** Solo la placa. Escuchas y hablas en DMR, YSF, D-Star, M17, P25 y NXDN desde el navegador del móvil. No emite nada por radio ni necesita antena.
- **Con un módem MMDVM: hotspot completo.** Añades un módem (por ejemplo, un HAT MMDVM de Raspberry Pi) y hablas con tu walkie, como en cualquier hotspot. La radio web sigue disponible. *Esta parte es experimental.*

**[Instálalo desde el navegador](https://pyopower.github.io/mmdvmhost-esp32/)**: conectas la placa por USB, rellenas tus datos y listo.

*English: a digital voice network radio (DMR, YSF, D-Star, M17, P25, NXDN) on a tiny ESP32-S3 board, used from your phone's browser. It works on its own, or with an MMDVM modem as a full hotspot for your handheld (experimental). [Install it from your browser](https://pyopower.github.io/mmdvmhost-esp32/). The installer and the board's pages are available in English. For licensed radio amateurs only.*

![Placa ESP32-S3 Super Mini junto a una moneda de 1 euro, dibujo a escala](img/tamano.svg)

> **Aviso**
> - **Solo para radioaficionados con licencia e indicativo legal.** Usa siempre tu propio indicativo y tu propio DMR ID, y respeta las normas de tu país y de cada red. Cada usuario es responsable de lo que transmite.
> - **Patentes:** la voz de DMR, YSF y NXDN usa AMBE+2, un método que puede estar protegido por patentes en algunos países. En EE. UU., la patente [US 8,359,197](https://patents.google.com/patent/US8359197B2/en) figura como activa hasta mayo de 2028. La licencia de este código no concede ningún derecho sobre patentes: comprueba si puedes usarlo donde vives. M17 usa Codec 2, que es libre.
> - Proyecto de aficionado, gratuito, experimental y **sin ninguna garantía**. No está asociado a DVSI, Yaesu, Motorola, BrandMeister, ADN Systems, TGIF ni al proyecto M17.

## Qué hace

- Escuchar y hablar desde el navegador en **DMR** (ADN Systems, BrandMeister, TGIF), **YSF**, **D-Star** (REF, XRF, DCS y XLX), **M17**, **P25** y **NXDN**.
- También **servidores DMR propios** (ADN, FreeDMR, HBlink y similares): en Ajustes, Añadir red, «Otro servidor DMR».
- Tiempo máximo de 3 minutos por cambio, con tonos de aviso en los últimos 10 segundos.
- Buscador único de TG y reflectores, canales guardados y últimos escuchados.
- Páginas en español e inglés.
- Instalador web, asistente de primer arranque desde el móvil y actualización por WiFi.
- Muestra el indicativo y el nombre de quien habla, y avisa cuando hay versión nueva para instalarla con un botón.
- Hotspot con un módem MMDVM: une tu walkie con varias redes DMR a la vez, por prefijo, y con reflectores YSF, D-Star, M17, P25 y NXDN (ver más abajo).
- Reflectores **URF** (multimodo) en su propia lista, por M17.
- **Mensajes a buscas (DAPNET)** desde la radio web, con tu cuenta de hampager.de y sin módem. Hasta 80 letras con tu indicativo delante, y eliges la zona de transmisores.
- **La placa hace de busca**: los mensajes de DAPNET para ti salen en la radio web, sin emitir nada. Hace falta que DAPNET te dé de alta un transmisor (support.hampager.de) y poner su nombre, su clave y tu número de busca en Ajustes.
- La tecla **WIRES-X** del walkie lista los reflectores YSF, busca y cambia de uno a otro (con módem).

## Cómo se ve

| La radio, en el móvil | El panel del hotspot, de Esteban HP3ICC |
|---|---|
| <img src="img/radio.png" width="230" alt="Radio web: canal elegido, últimos escuchados y botón para encenderla"> | <img src="img/panel.png" width="520" alt="Panel con el estado del hotspot, los modos, las últimas estaciones y la actividad por radio"> |

*Capturas con indicativos y datos inventados.*

## Estado

| Parte | Estado |
|---|---|
| Escuchar DMR e YSF | Probado en redes reales |
| Hablar en DMR (ADN) e YSF | Probado en redes reales |
| Hablar en BrandMeister y TGIF | Sin probar en la red real |
| M17 | Hablar, probado en un reflector URF real |
| iPhone | Sin probar |
| Escuchar P25 y NXDN | Voz de reflectores reales decodificada |
| Escuchar D-Star | Voz de reflectores REF reales decodificada |
| Hablar en P25 y NXDN | Probado con los reflectores oficiales en local; **falta probarlo en una red real** |
| Hablar en D-Star | Probado por DCS, XRF y REF en un reflector URF real; **falta probarlo en un reflector público** |
| Módem MMDVM en DMR, YSF, D-Star, M17, P25 y NXDN | DMR, YSF, D-Star y P25, probados por EA5SW con un módem real (MMDVM_HS por USB, placa N16R8); M17 y NXDN, solo con uno simulado |
| POCSAG | Todavía sin red con la que unirlos |

## Qué placa sirve

Hace falta un **ESP32-S3 con PSRAM**. Fíjate en las letras del modelo: `N` es la flash y `R` la PSRAM, en MB. El instalador reconoce la placa y graba el fichero que le toca, o avisa si no sirve.

| Placa | ¿Sirve? | Notas |
|---|---|---|
| **ESP32-S3 Super Mini** (chip ESP32-S3FH4R2) | ✅ **Recomendada** | Es la que usamos y en la que está probado todo |
| Otras ESP32-S3 con **R2** (N4R2, N8R2, N16R2) | ✅ Debería | Mismo fichero que la Super Mini; sin probar |
| ESP32-S3 con **R8** (N4R8, N8R8, N16R8) | ✅ Sí | Fichero propio, terminado en `-r8`; probado por EA5SW en una N16R8 |
| ESP32-S3 **sin R** (N4, N8, N16) | ❌ No | Sin PSRAM no hay memoria suficiente |
| ESP32 clásico (WROOM, WROVER) | ❌ No | Otro chip y sin USB propio; no hay versión |
| ESP32-S2, C3, C6, H2 | ❌ No | Un solo núcleo principal y poca memoria; algunos ni siquiera tienen WiFi |
| ESP8266 | ❌ No | Muy poca memoria |

Con más de 4 MB de flash funciona igual, pero solo se usan los primeros 4 MB.

Un ejemplo de Super Mini es [esta de AliExpress](https://www.aliexpress.com/item/1005006835920531.html). No tenemos relación con el vendedor; comprueba que la variante elegida sea la S3.

## Instalar

**Desde el navegador (recomendado).** Con Chrome o Edge en un ordenador, abre el [instalador](https://pyopower.github.io/mmdvmhost-esp32/), conecta la placa por USB y rellena indicativo, DMR ID, contraseñas de las redes y WiFi. Graba la placa, la configura y te dice qué dirección abrir. Tus datos van a la placa por el cable, no a internet. También sirve para actualizar sin perder los ajustes.

**A mano.** Descarga de Releases `mmdvmhost-esp32-completo.bin`, o `mmdvmhost-esp32-r8-completo.bin` si tu placa es R8, y grábalo con [esptool](https://github.com/espressif/esptool). **Borra todo lo que hubiera en la placa:**

```
pip install esptool
esptool --chip esp32s3 erase-flash
esptool --chip esp32s3 write-flash 0x0 mmdvmhost-esp32-completo.bin
```

Después, con el móvil, entra en la WiFi abierta `MMDVM-XXXX`. Se abre el asistente; si no, ve a `http://192.168.4.1`. Al terminar, vuelve a tu WiFi y abre la dirección que te ha mostrado, o `http://mmdvm.local`.

Si la placa no aparece, mantén pulsado BOOT mientras la enchufas.

**Para hablar** hay que entrar por `https://`. El navegador avisará de que el sitio no es seguro porque el certificado lo crea la propia placa: es normal, acéptalo.

**Si olvidas la clave**, mantén pulsado BOOT 10 segundos con la placa encendida y se borran los ajustes.

No abras la placa a internet: está pensada para tu red de casa.

**DNS:** la placa usa el de tu router. Solo si no contesta o no encuentra un nombre, pregunta a los de Cloudflare (1.1.1.1 y 1.0.0.1).

**Actualizar:** cuando hay versión nueva, **Ajustes** aparece con un punto. Entra y pulsa **Actualizar ahora**: el navegador la descarga y se la pasa a la placa, sin perder los ajustes. Desde una versión anterior a la 0.7.0, hazlo una vez a mano: en Ajustes, con el fichero `mmdvmhost-esp32.bin`, o `mmdvmhost-esp32-r8.bin` si es R8 (no el completo).

**Indicativos y nombres:** en DMR, P25 y NXDN, si una estación no manda su nombre, la placa pregunta por su ID a [radioid.net](https://radioid.net) y lo recuerda. Solo envía ese número. Se puede desactivar en Ajustes.

## Copia de la configuración

En **Ajustes, Sistema** se puede descargar la configuración a un fichero y volver a cargarla. Lleva las claves de la WiFi y de las redes sin cifrar. No incluye la clave de la web, un certificado propio ni los mensajes del busca (al cargar se conservan los de la placa). En una placa nueva hay que pasar antes por el asistente.

## Conectar un módem MMDVM

> Experimental: probado con un módem real por USB en DMR, YSF, D-Star y P25. Por los pines, y en M17 y NXDN, solo con uno simulado. Si lo pruebas, cuéntalo en Issues.

### Conectar al arrancar

Con módem, cada red de Ajustes tiene la casilla «Conectar al arrancar» (marcada de fábrica solo en las DMR). En P25 puede haber dos a la vez; en NXDN, YSF, D-Star y M17, una por modo. Caben cuatro redes fijas, además de la elegida en la web; en DMR hace falta además elegir «En el walkie».

El módem se puede conectar por los pines o por USB.

### Por USB

> Experimental. El firmware publicado no lo trae: se compila con `./compilar.sh usb` (o `./compilar.sh r8 usb`), y entonces no se actualiza solo.

Vale para módems con USB propio (CDC-ACM) o con conversor CH340, CP210x o FTDI. En **Ajustes, Módem de radio**, marca «El módem va por USB».

- El módem necesita **5 V en el USB**. Muchas placas no los sacan por su conector cuando hacen de host: usa un cable o concentrador OTG con alimentación propia.
- En una placa con **dos USB**, el módem va en el nativo (suele poner «USB» u «OTG»). El otro («UART» o «COM») sirve para grabar, ver la consola y configurar por cable.
- En una placa con un solo USB, ese puerto deja de servir de consola y de configuración por cable. Para grabarla, enchúfala al ordenador manteniendo BOOT pulsado. Para volver a los pines, desmarca la casilla en la web.

### Por los pines

Son tres cables de señal y la alimentación. TX va siempre con RX, cruzados:

| ESP32-S3 | Módem MMDVM | En un HAT de Raspberry Pi (conector de 40 pines) |
|---|---|---|
| GPIO1 (TX) | RX, entrada de datos | Pin 8 |
| GPIO2 (RX) | TX, salida de datos | Pin 10 |
| GND | GND | Pin 6 |
| 5V o 3V3 | Alimentación, según tu módem | 5 V: pines 2 y 4 · 3,3 V: pines 1 y 17 |

- Son los pines **GPIO1 y GPIO2**, no los rotulados TX y RX en la placa. Busca su posición en el esquema de la tuya.
- Las señales son de **3,3 V**. No conectes una señal de 5 V al ESP32: lo puedes dañar.
- Comprueba en la documentación de tu módem qué tensión necesita antes de darle corriente.
- Conecta la antena antes de encenderlo.

Después, en **Ajustes, Módem de radio**, marca que tienes un módem y pon la frecuencia (una permitida en tu país) y el código de color. En "Ajuste fino y pines" están la corrección de frecuencia, la potencia y los pines, por si prefieres otros. Al guardar, la placa se reinicia y ahí mismo verás si el módem contesta.

Cómo funciona:

- **En DMR**, el walkie está conectado a la vez a varias de tus redes y eliges con el número de TG:

  | En el walkie | Va a |
  |---|---|
  | `214` | TG 214 de la red sin prefijo |
  | `7000214` | TG 214 de la red con prefijo 7 |
  | `8000214` | TG 214 de la red con prefijo 8 |

  Al activar el módem por primera vez se reparten solas: ADN Systems sin prefijo, BrandMeister con el 7 y TGIF con el 8. Se cambia en Ajustes, al editar cada red (prefijos del 1 al 9, hasta 4 redes a la vez). Lo que llega de una red con prefijo se oye en su número largo, así que en el walkie conviene un canal con ese TG de recepción.
- **Con módem dúplex** (casilla «Mi módem es dúplex» en Ajustes, con dos frecuencias distintas), el walkie se programa en modo repetidor: recibe en la frecuencia de transmisión del módem y transmite en la de recepción. Cada red DMR puede ir en los dos slots (cada uno con el mismo de la red), en el TS1 o en el TS2: dos conversaciones a la vez, y una red sin prefijo en cada slot. Se elige al editar cada red.
- Si hablan en dos redes a la vez en el mismo slot, se oye una; la que acabas de usar tiene preferencia durante 10 segundos.
- Las llamadas privadas van a la última red que has usado.
- **En YSF, D-Star, M17, P25 y NXDN**, el walkie usa el reflector elegido en la radio web. En NXDN da igual el TG que marque el walkie: siempre sale por el del reflector. En P25 sale por la red del TG que marques, elegida al empezar a hablar; si ese TG es de una red guardada que no está conectada, no sale por ninguna, y si no es de ninguna red, sale por la elegida en la web o la primera de la lista.
- **Tecla WIRES-X (YSF):** el walkie recibe la lista de reflectores YSF de la placa, puede buscar por nombre, conectar y desconectar, aunque en la web tengas elegido otro modo. Salen primero los que tengas guardados; el walkie solo alcanza los 999 primeros, así que para el resto usa la búsqueda. No es la red WIRES-X de Yaesu, que es cerrada: son los reflectores YSF de siempre.
- **D-Star:** en el walkie pon `RPT1` = tu indicativo con una **B** en la octava posición, `RPT2` = tu indicativo con una **G** en la octava y `UR` = `CQCQCQ`. Aunque el hotspot sea símplex, el canal debe ir en modo repetidor (DUP) con desplazamiento 0.
- **Reflectores REF:** tu indicativo tiene que estar registrado en D-Star (dstargateway.org). Los DCS, XLX y XRF no lo piden.
- **NXDN** necesita tu NXDN ID: escríbelo en la radio web, en **Cambiar canal**, al elegir un reflector NXDN. P25 usa tu DMR ID.
- De fábrica **solo entra tu propio indicativo o DMR ID**. Se puede abrir a otros en el mismo apartado.
- Lo que dices desde el navegador va a la red, no a la radio.

### Pantalla Nextion

En **Ajustes, Módem de radio**, elige el diseño que lleve la pantalla (ON7LDS, L3 o L3 HS). La pantalla va a 9600 baudios, o 115200 en L3 HS, y se puede conectar de tres formas:

- **Puerto de pantalla del módem.** El firmware del módem tiene que admitir pantalla (`SERIAL_REPEATER`).
- **Pines de la placa**, por defecto TX 17 (al RX de la pantalla) y RX 18 (a su TX), más 5 V y GND. Vale con el módem por los pines o por USB.
- **USB de la placa**, con un adaptador CH340, CP210x, FTDI o CDC. Solo con el módem por los pines, y con un firmware compilado con `usb`.

En DMR, P25 y NXDN la placa pone el indicativo (y en DMR el nombre) preguntando a radioid.net; la primera vez que oye un ID tarda un momento. No hay NextionDriver: el resto de datos que ese programa añade no salen.

El firmware con Nextion se compila con `nextion` (ver Compilar).

## Compilar

Solo hace falta Docker:

```
./compilar.sh       # Super Mini y demás placas R2
./compilar.sh r8    # placas R8
```

Detrás se añade lo que se quiera incluir: `usb` (módem por USB) y `nextion` (pantalla Nextion). Por ejemplo, `./compilar.sh r8 usb nextion`.

La parte de voz del navegador ya viene compilada. Para rehacerla, y para comprimir las páginas de `web/` si las cambias: `web/compilar.sh`.

## Créditos

- **Esteban, HP3ICC**: panel [MMDVMHost Dashboard](https://github.com/hp3icc/mmdvmhost-dashboard), incluido con su permiso, y el [MMDVMHost multimodo](https://gitlab.com/hp3icc/MMDVMHost) del que parte este proyecto. También la idea de los DNS de reserva.
- **José, EA5SW**: módem por USB, configuración por UART, redes fijas al arrancar y dos redes P25, y las primeras pruebas con un módem real.
- **Jonathan Naylor, G4KLX**, y colaboradores: [MMDVMHost](https://github.com/g4klx/MMDVMHost). Cada fichero conserva sus autores.
- **arancormonk** y los autores de mbelib: [mbelib-neo](https://github.com/arancormonk/mbelib-neo).
- **David Rowe** y colaboradores: [Codec 2](https://github.com/drowe67/codec2).
- **Espressif**: [esptool-js](https://github.com/espressif/esptool-js) (Apache 2.0), con el que graba el instalador.
- **C31AG**: adaptación a ESP32, radio web y asistente.

## Licencia

GPL v2, como MMDVMHost (ver `LICENSE`). Codec 2 es LGPL 2.1 y mbelib-neo, GPL v2 o posterior. Los avisos de arriba informan de tu responsabilidad y no añaden condiciones a la licencia.
