# Compartir els jocs entre aparells (PC i Android)

Litsx2 pot oferir les carpetes que ja tens a la biblioteca a la resta d'instàncies de la mateixa
Wi-Fi. L'altre aparell les troba tot sol i les afegeix amb un toc. Els discs es llegeixen per la
xarxa mentre es juguen: no es copia res i no cal configurar cap compartició SMB, ni usuari, ni
contrasenya.

## Al PC (amfitrió)

1. Ajustos > **Jocs compartits** > activa **Comparteix les carpetes de joc d'aquest ordinador**.
2. Les carpetes que envia són les de **Llista de jocs** (les mateixes que escaneja la biblioteca).
3. Port HTTP per defecte: **8090**. L'anunci per UDP surt al port **19076**.
4. Al tallafoc de Windows, deixa passar **Litsx2** a la xarxa privada (TCP 8090 i UDP 19076).
5. Deixa Litsx2 obert mentre l'altre aparell juga.

## A Android (convidat)

1. Ajustos > **Xarxa** > **Xarxa local**.
2. Toca **Cerca jocs a prop**. Al cap d'uns segons surt el PC amb la seva adreça.
3. Toca **Afegeix a la biblioteca** al costat del PC. La carpeta queda afegida i la biblioteca es
   refresca sola.
4. Si el mòbil és Android 17 o més nou, dona el permís de **Xarxa local** quan el demani.

## Android i Android

1. A l'Android amfitrió: Ajustos > Xarxa > Xarxa local > activa **Comparteix les meves carpetes de
   jocs** i dona el permís de xarxa local.
2. A l'Android convidat: **Cerca jocs a prop** > **Afegeix a la biblioteca**.
3. Les dues carpetes compartides són les de la biblioteca de l'amfitrió.

## Si el PC o l'altre Android no surt a la llista

1. Els dos aparells han de ser a la **mateixa Wi-Fi** (mateix router). Alguns routers amb
   «aïllament de clients» no deixen parlar els aparells entre ells.
2. L'altre aparell ha de tenir l'opció de compartir **activada** i Litsx2 **obert**.
3. Android 17 o més nou: el permís de **Xarxa local** ha d'estar concedit a Ajustos d'Android >
   Aplicacions > Litsx2 > Permisos.
4. Al PC: el tallafoc ha de deixar entrar UDP 19076 i TCP 8090.
5. Al PC: comprova que **Llista de jocs** té almenys una carpeta. Si no en té, no hi ha res per
   compartir.
6. Si el PC surt però la carpeta queda buida, mira el registre del nucli: al PC hi surt
   `NetShare: sharing N game folder(s) on HTTP port 8090`.
