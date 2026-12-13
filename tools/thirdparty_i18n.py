#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 N2UGS
"""The flasher's texts for installing other projects' firmware (flash.tp.*), written into the i18n block of
flash/index.html and es/flash/index.html. Idempotent: python tools/thirdparty_i18n.py"""
import json
import os
import re

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EN = {
	"flash.tp.label": "Firmware",
	"flash.tp.n2ugs": "N2UGS Firmware (recommended)",
	"flash.tp.option": "{name} {version} (by {author})",
	"flash.tp.build": "Build",
	"flash.tp.project": "Project",
	"flash.tp.license": "License",
	"flash.tp.link_source": "Source code",
	"flash.tp.link_home": "Project site",
	"flash.tp.link_issues": "Report a problem to them",
	"flash.tp.notice_title": "{name} isn't made by N2UGS.",
	"flash.tp.notice_text": "This flasher downloads it from the project's own GitHub repository, checks it against the SHA-256 shown here, and installs it the same way as N2UGS Firmware: your backup comes first, and the bootloader is never written.",
	"flash.tp.notice_channels": "Your channels don't carry over. Program the radio afterwards with {name}'s own CPS.",
	"flash.tp.notice_codec": "The voice codec is taken from your radio or your Baofeng file, as for N2UGS Firmware.",
	"flash.tp.notice_codec_wavex": "WaveX keeps the voice codec in its own format, so this flasher converts the codec from your radio or your Baofeng file. If WaveX doesn't recognize it, WaveX installs without digital voice (FM still works).",
	"flash.tp.notice_back": "To come back, choose Install with N2UGS Firmware, or Restore to go back to Baofeng's firmware.",
	"flash.tp.notice_support": "Questions about {name}'s features go to its authors:",
	"flash.tp.loading": "Downloading {name} from its repository…",
	"flash.tp.checksum": "The file from {name}'s repository doesn't match the checksum this site lists, so nothing was installed. The project may have just published a new version: try again in a few hours.",
	"flash.tp.unavailable": "{name} could not be downloaded: {error}",
	"flash.tp.wavex_codec": "The codec is converted to WaveX's codec slot ({name}).",
	"flash.tp.wavex_unknown": "WaveX doesn't recognize this codec, so it installs without digital voice (FM still works).",
	"flash.tp.wavex_none": "None (FM works; no digital voice)",
	"flash.tp.wavex_unknown_long": "WaveX doesn't recognize the codec this flasher found, so WaveX installs without digital voice. FM and everything else still work. To add digital voice, go back and pick Baofeng's own DM-32 firmware file (01.032 to 01.050) at the backup step, or run WaveX's installer later with that file.",
	"flash.tp.done": "{name} {version} is installed, and every sector was verified.",
	"flash.tp.done_cycle": "Turn the radio off and on. It starts the new firmware.",
	"flash.tp.done_back": "Your backup is kept in this browser and was downloaded. Restore puts the radio back the way it was.",
}
ES = {
	"flash.tp.label": "Firmware",
	"flash.tp.n2ugs": "Firmware N2UGS (recomendado)",
	"flash.tp.option": "{name} {version} (de {author})",
	"flash.tp.build": "Compilación",
	"flash.tp.project": "Proyecto",
	"flash.tp.license": "Licencia",
	"flash.tp.link_source": "Código fuente",
	"flash.tp.link_home": "Sitio del proyecto",
	"flash.tp.link_issues": "Reportarles un problema",
	"flash.tp.notice_title": "{name} no es de N2UGS.",
	"flash.tp.notice_text": "Este flasher lo descarga del repositorio de GitHub del propio proyecto, lo compara con el SHA-256 que se muestra aquí y lo instala igual que el firmware N2UGS: primero tu copia de seguridad, y el bootloader nunca se escribe.",
	"flash.tp.notice_channels": "Tus canales no se conservan. Después programa la radio con el CPS de {name}.",
	"flash.tp.notice_codec": "El códec de voz se toma de tu radio o de tu archivo de Baofeng, igual que con el firmware N2UGS.",
	"flash.tp.notice_codec_wavex": "WaveX guarda el códec de voz en su propio formato, así que este flasher convierte el códec de tu radio o de tu archivo de Baofeng. Si WaveX no lo reconoce, se instala sin voz digital (FM sigue funcionando).",
	"flash.tp.notice_back": "Para volver, elige Instalar con el firmware N2UGS, o Restaurar para volver al firmware de Baofeng.",
	"flash.tp.notice_support": "Las preguntas sobre las funciones de {name} van a sus autores:",
	"flash.tp.loading": "Descargando {name} de su repositorio…",
	"flash.tp.checksum": "El archivo del repositorio de {name} no coincide con la suma de verificación que lista este sitio, así que no se instaló nada. Puede que el proyecto acabe de publicar una versión nueva: inténtalo de nuevo en unas horas.",
	"flash.tp.unavailable": "No se pudo descargar {name}: {error}",
	"flash.tp.wavex_codec": "El códec se convierte a la ranura de códec de WaveX ({name}).",
	"flash.tp.wavex_unknown": "WaveX no reconoce este códec, así que se instala sin voz digital (FM sigue funcionando).",
	"flash.tp.wavex_none": "Ninguno (FM funciona; sin voz digital)",
	"flash.tp.wavex_unknown_long": "WaveX no reconoce el códec que encontró este flasher, así que WaveX se instala sin voz digital. FM y todo lo demás siguen funcionando. Para añadir voz digital, vuelve y elige el archivo de firmware DM-32 de Baofeng (01.032 a 01.050) en el paso de la copia de seguridad, o ejecuta más tarde el instalador de WaveX con ese archivo.",
	"flash.tp.done": "{name} {version} está instalado y se verificó cada sector.",
	"flash.tp.done_cycle": "Apaga y enciende la radio. Arranca con el firmware nuevo.",
	"flash.tp.done_back": "Tu copia de seguridad se guarda en este navegador y se descargó. Restaurar deja la radio como estaba.",
}


def main():
	for name, texts in (("flash/index.html", EN), ("es/flash/index.html", ES)):
		path = os.path.join(ROOT, name)
		s = open(path, encoding="utf-8").read()
		m = re.search(r'(<script type="application/json" id="i18n">)(.*?)(</script>)', s, re.S)
		d = json.loads(m.group(2))
		d.update(texts)
		body = json.dumps(d, ensure_ascii=False, separators=(",", ":")).replace("</", "<\\/")
		s = s[:m.start(2)] + body + s[m.end(2):]
		open(path, "w", encoding="utf-8", newline="\n").write(s)
		print(name, len(texts), "texts")


if __name__ == "__main__":
	main()
