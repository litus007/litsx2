# Prova del mode Link (i.Link HLE)

El mode Link enllaça dues instàncies de Litsx2 per UDP. Funciona entre dos PCs, entre un PC i un Android, i entre dos Android, sempre a la mateixa xarxa local.

## Configuració

Ha de ser igual als dos costats:

| Camp | Valor |
|---|---|
| Activa el port i.Link | Sí |
| Port UDP | 19073 (o un altre de lliure) |
| Identificador | Diferent a cada costat (1 i 2) |

I a més:

- **Amfitrió** (node 0): PC o Android. No necessita adreça.
- **Convidat** (node 1): necessita l'adreça IPv4 de l'amfitrió. A la mateixa màquina: `127.0.0.1`. Per xarxa local: la IP de l'amfitrió (PC o Android), per exemple `192.168.1.42`.

Com trobar la IPv4 de l'amfitrió:

- **Windows**: `ipconfig` i mira «Adreça IPv4» de la targeta Wi-Fi o Ethernet.
- **Android**: Ajustos d'Android > Xarxa i Internet > Wi-Fi > toca la xarxa connectada i mira «Adreça IP».

On es configura:

- **Windows**: Ajustos > i.Link.
- **Android**: Ajustos > Xarxa > «Mode Link i.Link (Time Crisis 2/3)».
- **INI** (alternativa): secció `[EmuCore/iLink]` amb `Enabled`, `Host`, `Address`, `Port`, `PeerId`.

Els canvis s'apliquen en iniciar un joc o la BIOS. Cal reiniciar el joc si ja estava en marxa.

## Xarxa

- Els dos aparells han d'anar a la mateixa xarxa local (mateix router, mateixa subxarxa).
- Al PC amfitrió, el tallafoc de Windows ha de permetre l'entrada UDP al port 19073. Si surt l'avís, accepta la xarxa privada.
- L'Android ha de tenir permisos d'Internet (l'app ja els demana).
- **Android 17 o més nou**: cal el permís «Xarxa local». L'app el demana en activar el mode iLink. Si el vas rebutjar, torna'l a donar a Ajustos d'Android > Aplicacions > Litsx2 > Permisos > Dispositius propers. Sense aquest permís, l'Android no envia ni rep res a la Wi-Fi, i el link no arrenca.
- Els dos aparells han de poder veure's: alguns routers amb «aïllament de clients» bloquegen el trànsit entre dispositius de la mateixa Wi-Fi.

## Ordre recomanat

1. Obre el joc (Time Crisis 2 o 3) a l'amfitrió i deixa'l a la pantalla d'inici o al menú Link.
2. Obre el mateix joc al convidat.
3. Comprova al registre del nucli que surten les línies:
   - `iLink HLE: host node 0, UDP port 19073 (peer node 1)`
   - `iLink HLE: guest node 1, UDP port 19073 (peer node 0)`
   - `iLink HLE: peer node 1 found` / `peer node 0 found` quan es troben.
   - En fer un reset de bus: `iLink HLE: bus reset -> generation N, two nodes`
   - Les primeres dades: `first remote write from node` o `first remote read`.
4. Si continues veient `one node`, els paquets no arriben: revisa el tallafoc, la IP i que el port sigui el mateix.
5. Entra al mode Link del joc als dos costats i tria 2 jugadors.

## Si el link no arrenca


Mira-ho en aquest ordre:

1. **Port diferent** entre els dos costats. Ha de ser el mateix.
2. **Adreça del convidat**. Ha de ser la IPv4 de l'amfitrió, no `127.0.0.1` si són aparells diferents.
3. **Rols invertits**. Un amfitrió i un convidat, mai dos amfitrions.
4. **Permís de xarxa local** a l'Android (Android 17+).
5. **Tallafoc de Windows** al PC amfitrió: permet UDP 19073 a la xarxa privada.
6. **Xarxes diferents o aïllament de clients** al router. Prova els dos aparells al mateix Wi-Fi i sense aïllament.
7. **Versions diferents** de Litsx2. El PC i l'Android han de portar la mateixa versió del mode iLink.
8. **Registre del nucli**: si surt `one node` en comptes de `two nodes`, els paquets no arriben. Si surt `two nodes` però el joc no avança, mira si surt `iLink HLE: TrRead timed out`.

Guarda el registre del nucli (`Logs/pcsx2.log` al Windows; registre d'Android a l'app) i apunta quina pantalla es queda el joc i quina crida `sce1394*` falla.

## PC com a amfitrió i Android com a convidat

1. PC: Ajustos > i.Link > activa, rol **amfitrió**, port 19073.
2. PC: apunta la IPv4 (`ipconfig`).
3. Android: Ajustos > Xarxa > i.Link > activa, rol **convidat**, adreça = IPv4 del PC, port 19073, identificador 2.
4. Android: dona el permís de xarxa local si el demana.
5. Inicia el joc primer al PC i després a l'Android. Tria el mode Link als dos costats.

## Android com a amfitrió i Android com a convidat

1. Android amfitrió: Ajustos > Xarxa > i.Link > activa, rol **amfitrió**, port 19073. Dona el permís de xarxa local.
2. Android amfitrió: apunta la IPv4 (Ajustos d'Android > Wi-Fi).
3. Android convidat: Ajustos > Xarxa > i.Link > activa, rol **convidat**, adreça = IPv4 de l'amfitrió, port 19073, identificador 2. Dona el permís de xarxa local.
4. Inicia el joc primer a l'amfitrió i després al convidat.
5. Tria el mode Link als dos costats.

Nota: el convidat no obre cap port. Envia a l'amfitrió i l'amfitrió aprèn la seva adreça, així que no cal fer res al tallafoc del mòbil.
