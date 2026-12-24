# MMDVMHost en ESP32-S3

Radio digital de red en una placa ESP32-S3 de pocos euros, manejada desde el navegador del móvil. Sin ordenador, sin Raspberry Pi y sin instalar ninguna aplicación.

**[Instálalo desde el navegador](https://pyopower.github.io/mmdvmhost-esp32/)**: conectas la placa por USB, rellenas tus datos y listo.

*English: a digital voice network radio (DMR, YSF, M17) on a tiny ESP32-S3 board, used from your phone's browser. [Install it from your browser](https://pyopower.github.io/mmdvmhost-esp32/). The installer and the board's pages are available in English. For licensed radio amateurs only.*

![Placa ESP32-S3 Super Mini junto a una moneda de 1 euro, dibujo a escala](img/tamano.svg)

> **Aviso**
> - **Solo para radioaficionados con licencia e indicativo legal.** Usa siempre tu propio indicativo y tu propio DMR ID, y respeta las normas de tu país y de cada red. Cada usuario es responsable de lo que transmite.
> - **Patentes:** la voz de DMR e YSF usa AMBE+2, un método que puede estar protegido por patentes en algunos países. En EE. UU., la patente [US 8,359,197](https://patents.google.com/patent/US8359197B2/en) figura como activa hasta mayo de 2028. La licencia de este código no concede ningún derecho sobre patentes: comprueba si puedes usarlo donde vives. M17 usa Codec 2, que es libre.
> - Proyecto de aficionado, gratuito, experimental y **sin ninguna garantía**. No está asociado a DVSI, Yaesu, Motorola, BrandMeister, ADN Systems, TGIF ni al proyecto M17.

## Qué hace

- Escuchar y hablar desde el navegador en **DMR** (ADN Systems, BrandMeister, TGIF), **YSF** y **M17**.
- Buscador único de TG y reflectores, canales guardados y últimos escuchados.
- Páginas en español e inglés.
- Instalador web, asistente de primer arranque desde el móvil y actualización por WiFi.
- MMDVMHost multimodo dentro de la placa, para conectar un módem (ver más abajo).

## Estado

| Parte | Estado |
|---|---|
| Escuchar DMR e YSF | Probado en redes reales |
| Hablar en DMR (ADN) e YSF | Probado en redes reales |
| Hablar en BrandMeister y TGIF | Sin probar en la red real |
| M17 | Probado solo contra un reflector de pruebas |
| iPhone | Sin probar |
| Módem MMDVM | Sin probar, y **todavía no unido a las redes** |

## Qué necesitas

Una placa **ESP32-S3 con al menos 4 MB de flash y 2 MB de PSRAM (quad)**. Se desarrolla con una ESP32-S3 Super Mini (chip ESP32-S3FH4R2), por ejemplo [esta de AliExpress](https://www.aliexpress.com/item/1005006835920531.html). Es solo un ejemplo: no tenemos relación con el vendedor, y conviene comprobar que la variante elegida sea la S3. Las placas con PSRAM octal (8 MB) necesitan cambiar `CONFIG_SPIRAM_MODE_QUAD` por `CONFIG_SPIRAM_MODE_OCT` y compilar.

## Instalar

**Desde el navegador (recomendado).** Con Chrome o Edge en un ordenador, abre el [instalador](https://pyopower.github.io/mmdvmhost-esp32/), conecta la placa por USB y rellena indicativo, DMR ID, contraseñas de las redes y WiFi. Graba la placa, la configura y te dice qué dirección abrir. Tus datos van a la placa por el cable, no a internet. También sirve para actualizar sin perder los ajustes.

**A mano.** Descarga `mmdvmhost-esp32-completo.bin` de Releases y grábalo con [esptool](https://github.com/espressif/esptool). **Borra todo lo que hubiera en la placa:**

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

**Actualizar:** en Ajustes, con el fichero `mmdvmhost-esp32.bin` (no el completo). Conserva los ajustes.

## Conectar un módem MMDVM

> Experimental: el código está, pero no se ha probado con un módem real. Hoy la radio web y el módem van por separado: **lo que recibe el módem todavía no sale a las redes, ni al revés.**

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

El firmware viene sin módem (`Protocol=null`). Para usarlo, cambia `data/MMDVM.ini`, compila, borra la placa y graba la imagen completa (como en Instalar; si no la borras, sigue usando la configuración anterior):

```ini
[Info]
RXFrequency=433000000
TXFrequency=433000000

[Modem]
Protocol=uart
UARTPort=uart1:1,2
UARTSpeed=115200
```

`UARTPort` es `uart1:TX,RX`, por si prefieres otros pines. Pon tu indicativo, tu ID y una frecuencia permitida en tu país, y revisa las secciones `[Info]` y `[Modem]` según tu módem.

## Compilar

Solo hace falta Docker:

```
./compilar.sh
```

La parte de voz del navegador ya viene compilada. Para rehacerla: `web/compilar.sh`.

## Créditos

- **Esteban, HP3ICC**: panel [MMDVMHost Dashboard](https://github.com/hp3icc/mmdvmhost-dashboard), incluido con su permiso, y el [MMDVMHost multimodo](https://gitlab.com/hp3icc/MMDVMHost) del que parte este proyecto.
- **Jonathan Naylor, G4KLX**, y colaboradores: [MMDVMHost](https://github.com/g4klx/MMDVMHost). Cada fichero conserva sus autores.
- **arancormonk** y los autores de mbelib: [mbelib-neo](https://github.com/arancormonk/mbelib-neo).
- **David Rowe** y colaboradores: [Codec 2](https://github.com/drowe67/codec2).
- **Espressif**: [esptool-js](https://github.com/espressif/esptool-js) (Apache 2.0), con el que graba el instalador.
- **C31AG**: adaptación a ESP32, radio web y asistente.

## Licencia

GPL v2, como MMDVMHost (ver `LICENSE`). Codec 2 es LGPL 2.1 y mbelib-neo, GPL v2 o posterior. Los avisos de arriba informan de tu responsabilidad y no añaden condiciones a la licencia.
