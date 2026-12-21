# Prova del mode Link (i.Link HLE)

El mode Link enllaça dues instàncies de Litsx2 per UDP. Funciona entre dos PCs, entre un PC i un Android, i entre dos Android, sempre a la mateixa xarxa local.

## Configuració (automàtica, la normal)

No cal configurar res: el port i.Link ve activat de sèrie i la connexió és automàtica.

1. Els dos aparells a la mateixa Wi-Fi (o cable).
2. Obre el mateix joc (Time Crisis 2 o 3) als dos.
3. Entra al mode Link del joc als dos costats i tria 2 jugadors.

Què passa per sota: en obrir el joc, cada aparell busca l'altre al port UDP 19073. Si n'hi ha un de sol, es queda com a **amfitrió** (node 0) i espera; si n'hi ha dos, es posen d'acord sols (un fa d'amfitrió i l'altre de convidat, node 1) i el convidat envia a l'adreça de l'amfitrió. L'amfitrió continua responent, així que si obres el joc primer en un aparell i després en l'altre, també es troben.

Si un dia no pots o no vols dependre de la xarxa local per difusió, pots desactivar «Connexió automàtica» a les dues bandes i configurar-ho a mà:

| Camp | Valor |
|---|---|
| Connexió automàtica | No |
| Port UDP | 19073 (o un altre de lliure), igual als dos costats |
| Identificador | Diferent a cada costat (1 i 2) |

- **Amfitrió** (node 0): PC o Android. No necessita adreça.
- **Convidat** (node 1): necessita l'adreça IPv4 de l'amfitrió. A la mateixa màquina: `127.0.0.1`. Per xarxa local: la IP de l'amfitrió (PC o Android), per exemple `192.168.1.42`.

Com trobar la IPv4 de l'amfitrió:

- **Windows**: `ipconfig` i mira «Adreça IPv4» de la targeta Wi-Fi o Ethernet.
- **Android**: Ajustos d'Android > Xarxa i Internet > Wi-Fi > toca la xarxa connectada i mira «Adreça IP».

On es configura:

- **Windows**: Ajustos > i.Link.
- **Android**: Ajustos > Xarxa > «Mode Link i.Link (Time Crisis 2/3)».
- **INI** (alternativa): secció `[EmuCore/iLink]` amb `Enabled`, `Auto`, `Host`, `Address`, `Port`, `PeerId`.

Els canvis s'apliquen en iniciar un joc o la BIOS. Cal reiniciar el joc si ja estava en marxa.

## Xarxa

- Els dos aparells han d'anar a la mateixa xarxa local (mateix router, mateixa subxarxa).
- Al PC amfitrió, el tallafoc de Windows ha de permetre l'entrada UDP al port 19073. Si surt l'avís, accepta la xarxa privada.
- L'Android ha de tenir permisos d'Internet (l'app ja els demana).
- **Android 17 o més nou**: cal el permís «Xarxa local». L'app el demana en activar el mode iLink. Si el vas rebutjar, torna'l a donar a Ajustos d'Android > Aplicacions > Litsx2 > Permisos > Dispositius propers. Sense aquest permís, l'Android no envia ni rep res a la Wi-Fi, i el link no arrenca.
- Els dos aparells han de poder veure's: alguns routers amb «aïllament de clients» bloquegen el trànsit entre dispositius de la mateixa Wi-Fi.

## Ordre recomanat

1. Obre el joc (Time Crisis 2 o 3) en un aparell i deixa'l a la pantalla d'inici o al menú Link. Al registre surt `iLink HLE: looking for another device on UDP port 19073` i, si no hi ha ningú, `iLink HLE: auto -> host node 0, UDP port 19073 (waiting for node 1)`.
2. Obre el mateix joc a l'altre aparell. Al registre surt `looking for another device` i `iLink HLE: auto -> guest node 1, host <IP>:19073`. Al primer aparell surt `peer node 1 found`.
3. Comprova al registre del nucli que surten les línies:
   - `iLink HLE: peer node 1 found` / `peer node 0 found` quan es troben.
   - En fer un reset de bus: `iLink HLE: bus reset -> generation N, two nodes`
   - Les primeres dades: `first remote write from node` o `first remote read`.
4. Si continues veient `one node`, els paquets no arriben: revisa el tallafoc, la IP i que el port sigui el mateix (o que no hi hagi cap altra app fent servir el 19073).
5. Entra al mode Link del joc als dos costats i tria 2 jugadors.

## Si el link no arrenca


Mira-ho en aquest ordre:

1. **Connexió automàtica desactivada** en un dels dos aparells, o feta servir només en un. Amb la connexió automàtica, no cal tocar el rol ni l'adreça.
2. **Permís de xarxa local** a l'Android (Android 17+).
3. **Tallafoc de Windows** al PC amfitrió: permet UDP 19073 a la xarxa privada (entrada i sortida).
4. **Xarxes diferents o aïllament de clients** al router. La difusió UDP no passa entre xarxes diferents ni amb aïllament de clients. En aquest cas, desactiva la connexió automàtica i posa la IP a mà.
5. **Mode manual**: el port ha de ser el mateix als dos costats, l'adreça del convidat ha de ser la IPv4 de l'amfitrió, i un ha de ser amfitrió i l'altre convidat.
6. **Versions diferents** de Litsx2. El PC i l'Android han de portar la mateixa versió del mode iLink.
7. **Registre del nucli**: si surt `one node` en comptes de `two nodes`, els paquets no arriben. Si surt `two nodes` però el joc no avança, mira si surt `iLink HLE: TrRead timed out`.

Guarda el registre del nucli (`Logs/pcsx2.log` al Windows; registre d'Android a l'app) i apunta quina pantalla es queda el joc i quina crida `sce1394*` falla.

## PC i Android

1. PC i Android a la mateixa Wi-Fi. Al PC, si el tallafoc demana permís per a Litsx2, accepta la xarxa privada.
2. Android: dona el permís de xarxa local si el demana.
3. Inicia el joc al PC i després a l'Android (o al revés). Amb la connexió automàtica es posen d'acord sols.
4. Tria el mode Link als dos costats.

## Dos Android

1. Els dos a la mateixa Wi-Fi, amb el permís de xarxa local donat.
2. Inicia el joc en un i després a l'altre.
3. Tria el mode Link als dos costats.

Nota: el convidat no obre cap port. Envia a l'amfitrió i l'amfitrió aprèn la seva adreça, així que no cal fer res al tallafoc del mòbil.

Nota: el mode automàtic fa servir difusió UDP al port 19073. Si el router la bloqueja, desactiva «Connexió automàtica» als dos costats i configura el rol i l'adreça a mà com abans.
