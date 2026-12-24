// SPDX-License-Identifier: MIT
// Copyright (c) 2026 N2UGS
// What's new: once per release, a window with what changed in the firmware and the CPS (data/changes.json, newest
// first), and again from any [data-whatsnew] button. Remembers the release seen in this browser only.
// Release emails: any [data-notify] button shows how to have GitHub email each release (Watch > Custom > Releases).
// GitHub holds the subscription; the site takes no address.

const KEY = "n2ugs-whatsnew";
const body = document.body;
const root = body.dataset.root ?? "";
const home = body.dataset.home ?? "";
const lang = (document.documentElement.lang || "en").split("-")[0];
const UI = {
	en: { heading: "What's new", fw: "Firmware", cps: "CPS", radio: "On the radio", editor: "In the CPS",
		how: "How to update", flash: "Update the Radio", close: "Got It", dismiss: "Close" },
	es: { heading: "Novedades", fw: "Firmware", cps: "CPS", radio: "En la radio", editor: "En el CPS",
		how: "Cómo actualizar", flash: "Actualizar la radio", close: "Entendido", dismiss: "Cerrar" },
	pl: { heading: "Co nowego", fw: "Oprogramowanie", cps: "CPS", radio: "W radiu", editor: "W CPS",
		how: "Jak zaktualizować", flash: "Zaktualizuj radio", close: "Rozumiem", dismiss: "Zamknij" },
	fr: { heading: "Nouveautés", fw: "Firmware", cps: "CPS", radio: "Sur la radio", editor: "Dans le CPS",
		how: "Comment mettre à jour", flash: "Mettre à jour la radio", close: "Compris", dismiss: "Fermer" },
	ru: { heading: "Что нового", fw: "Прошивка", cps: "CPS", radio: "На рации", editor: "В CPS",
		how: "Как обновиться", flash: "Обновить рацию", close: "Понятно", dismiss: "Закрыть" },
	de: { heading: "Neuigkeiten", fw: "Firmware", cps: "CPS", radio: "Am Funkgerät", editor: "In der CPS",
		how: "So aktualisieren Sie", flash: "Funkgerät aktualisieren", close: "Verstanden", dismiss: "Schließen" },
	it: { heading: "Novità", fw: "Firmware", cps: "CPS", radio: "Sulla radio", editor: "Nel CPS",
		how: "Come aggiornare", flash: "Aggiorna la radio", close: "Ho capito", dismiss: "Chiudi" },
	pt: { heading: "Novidades", fw: "Firmware", cps: "CPS", radio: "No rádio", editor: "No CPS",
		how: "Como atualizar", flash: "Atualizar o rádio", close: "Entendi", dismiss: "Fechar" },
	sr: { heading: "Šta je novo", fw: "Firmver", cps: "CPS", radio: "Na radiju", editor: "U CPS-u",
		how: "Kako ažurirati", flash: "Ažuriraj radio", close: "Razumem", dismiss: "Zatvori" },
	el: { heading: "Τι νέο υπάρχει", fw: "Firmware", cps: "CPS", radio: "Στον ασύρματο", editor: "Στο CPS",
		how: "Πώς γίνεται η ενημέρωση", flash: "Ενημέρωση ασυρμάτου", close: "Εντάξει", dismiss: "Κλείσιμο" },
	fil: { heading: "Ano ang bago", fw: "Firmware", cps: "CPS", radio: "Sa radyo", editor: "Sa CPS",
		how: "Paano mag-update", flash: "I-update ang Radyo", close: "Sige", dismiss: "Isara" },
	ms: { heading: "Apa yang baharu", fw: "Firmware", cps: "CPS", radio: "Pada radio", editor: "Dalam CPS",
		how: "Cara mengemas kini", flash: "Kemas Kini Radio", close: "Faham", dismiss: "Tutup" },
	/* more languages: tools/langs.py */
};
const T = UI[lang] || UI.en;
// The words in <b> are GitHub's own (its pages are in English)
const NOTIFY = {
	en: { open: "Email Me About New Releases", title: "Get an email for each release", lead: "GitHub sends the emails, so you need a free GitHub account. This site never sees your address.", s1: "Open the N2UGS page on GitHub and sign in.", s2: "Press <b>Watch</b> at the top, then <b>Custom</b>.", s3: "Tick <b>Releases</b> and press <b>Apply</b>.", note: "No email? Turn on email for <b>Watching</b> in your {a}GitHub notification settings{/a}. To stop, choose <b>Watch</b> again and untick Releases.", go: "Open GitHub", discord: "No GitHub account? New releases are also posted on our Discord.", join: "Join the Discord" },
	es: { open: "Avisarme por correo de nuevas versiones", title: "Recibe un correo con cada versión", lead: "GitHub envía los correos, así que necesitas una cuenta gratuita de GitHub. Este sitio nunca ve tu dirección.", s1: "Abre la página de N2UGS en GitHub e inicia sesión.", s2: "Pulsa <b>Watch</b> arriba y luego <b>Custom</b>.", s3: "Marca <b>Releases</b> y pulsa <b>Apply</b>.", note: "¿No llega nada? Activa el correo para <b>Watching</b> en los {a}ajustes de notificaciones de GitHub{/a}. Para dejar de recibirlos, vuelve a <b>Watch</b> y desmarca Releases.", go: "Abrir GitHub", discord: "¿No tienes cuenta de GitHub? Las nuevas versiones también se publican en nuestro Discord.", join: "Unirse a Discord" },
	pl: { open: "Powiadom mnie e-mailem o nowych wersjach", title: "Otrzymuj e-mail o każdej wersji", lead: "E-maile wysyła GitHub, więc potrzebne jest darmowe konto GitHub. Ta strona nigdy nie widzi Twojego adresu.", s1: "Otwórz stronę N2UGS na GitHubie i zaloguj się.", s2: "Naciśnij <b>Watch</b> u góry, a potem <b>Custom</b>.", s3: "Zaznacz <b>Releases</b> i naciśnij <b>Apply</b>.", note: "Brak e-maili? Włącz e-mail dla <b>Watching</b> w {a}ustawieniach powiadomień GitHuba{/a}. Aby zrezygnować, wybierz ponownie <b>Watch</b> i odznacz Releases.", go: "Otwórz GitHub", discord: "Nie masz konta GitHub? Nowe wersje ogłaszamy też na naszym Discordzie.", join: "Dołącz do Discorda" },
	fr: { open: "M'avertir des nouvelles versions par e-mail", title: "Recevez un e-mail à chaque version", lead: "C'est GitHub qui envoie les e-mails : il faut un compte GitHub gratuit. Ce site ne voit jamais votre adresse.", s1: "Ouvrez la page N2UGS sur GitHub et connectez-vous.", s2: "Appuyez sur <b>Watch</b> en haut, puis sur <b>Custom</b>.", s3: "Cochez <b>Releases</b> et appuyez sur <b>Apply</b>.", note: "Pas d'e-mail ? Activez l'e-mail pour <b>Watching</b> dans vos {a}paramètres de notification GitHub{/a}. Pour arrêter, revenez à <b>Watch</b> et décochez Releases.", go: "Ouvrir GitHub", discord: "Pas de compte GitHub ? Les nouvelles versions sont aussi annoncées sur notre Discord.", join: "Rejoindre le Discord" },
	ru: { open: "Сообщать о новых версиях по почте", title: "Письмо о каждой новой версии", lead: "Письма отправляет GitHub, поэтому нужна бесплатная учётная запись GitHub. Этот сайт не видит ваш адрес.", s1: "Откройте страницу N2UGS на GitHub и войдите.", s2: "Нажмите вверху <b>Watch</b>, затем <b>Custom</b>.", s3: "Отметьте <b>Releases</b> и нажмите <b>Apply</b>.", note: "Писем нет? Включите почту для <b>Watching</b> в {a}настройках уведомлений GitHub{/a}. Чтобы отписаться, снова откройте <b>Watch</b> и снимите отметку Releases.", go: "Открыть GitHub", discord: "Нет учётной записи GitHub? О новых версиях мы также пишем в нашем Discord.", join: "Перейти в Discord" },
	de: { open: "Bei neuen Versionen per E-Mail benachrichtigen", title: "E-Mail bei jeder neuen Version", lead: "GitHub verschickt die E-Mails, daher brauchen Sie ein kostenloses GitHub-Konto. Diese Website sieht Ihre Adresse nie.", s1: "Öffnen Sie die N2UGS-Seite auf GitHub und melden Sie sich an.", s2: "Klicken Sie oben auf <b>Watch</b> und dann auf <b>Custom</b>.", s3: "Setzen Sie das Häkchen bei <b>Releases</b> und klicken Sie auf <b>Apply</b>.", note: "Keine E-Mail? Schalten Sie E-Mail für <b>Watching</b> in Ihren {a}GitHub-Benachrichtigungseinstellungen{/a} ein. Zum Abbestellen wählen Sie wieder <b>Watch</b> und entfernen das Häkchen bei Releases.", go: "GitHub öffnen", discord: "Kein GitHub-Konto? Neue Versionen werden auch auf unserem Discord angekündigt.", join: "Discord beitreten" },
	it: { open: "Avvisami via e-mail delle nuove versioni", title: "Ricevi un'e-mail per ogni versione", lead: "Le e-mail le invia GitHub, quindi serve un account GitHub gratuito. Questo sito non vede mai il tuo indirizzo.", s1: "Apri la pagina N2UGS su GitHub e accedi.", s2: "Premi <b>Watch</b> in alto, poi <b>Custom</b>.", s3: "Seleziona <b>Releases</b> e premi <b>Apply</b>.", note: "Nessuna e-mail? Attiva l'e-mail per <b>Watching</b> nelle {a}impostazioni di notifica di GitHub{/a}. Per smettere, torna su <b>Watch</b> e deseleziona Releases.", go: "Apri GitHub", discord: "Non hai un account GitHub? Le nuove versioni sono annunciate anche sul nostro Discord.", join: "Entra nel Discord" },
	pt: { open: "Avisar-me por e-mail sobre novas versões", title: "Receba um e-mail a cada versão", lead: "O GitHub envia os e-mails, então você precisa de uma conta gratuita do GitHub. Este site nunca vê o seu endereço.", s1: "Abra a página do N2UGS no GitHub e entre na sua conta.", s2: "Clique em <b>Watch</b> no topo e depois em <b>Custom</b>.", s3: "Marque <b>Releases</b> e clique em <b>Apply</b>.", note: "Não chegou e-mail? Ative o e-mail para <b>Watching</b> nas {a}configurações de notificação do GitHub{/a}. Para parar, volte em <b>Watch</b> e desmarque Releases.", go: "Abrir o GitHub", discord: "Não tem conta no GitHub? As novas versões também são anunciadas no nosso Discord.", join: "Entrar no Discord" },
	sr: { open: "Obavesti me e-poštom o novim verzijama", title: "E-poruka za svaku novu verziju", lead: "Poruke šalje GitHub, pa vam treba besplatan GitHub nalog. Ovaj sajt nikada ne vidi vašu adresu.", s1: "Otvorite N2UGS stranicu na GitHubu i prijavite se.", s2: "Pritisnite <b>Watch</b> na vrhu, zatim <b>Custom</b>.", s3: "Označite <b>Releases</b> i pritisnite <b>Apply</b>.", note: "Nema poruka? Uključite e-poštu za <b>Watching</b> u {a}podešavanjima obaveštenja na GitHubu{/a}. Da prestanete, ponovo izaberite <b>Watch</b> i poništite Releases.", go: "Otvori GitHub", discord: "Nemate GitHub nalog? Nove verzije objavljujemo i na našem Discordu.", join: "Pridruži se Discordu" },
	el: { open: "Ειδοποίηση με email για νέες εκδόσεις", title: "Λάβετε email για κάθε έκδοση", lead: "Τα email τα στέλνει το GitHub, οπότε χρειάζεστε έναν δωρεάν λογαριασμό GitHub. Αυτός ο ιστότοπος δεν βλέπει ποτέ τη διεύθυνσή σας.", s1: "Ανοίξτε τη σελίδα N2UGS στο GitHub και συνδεθείτε.", s2: "Πατήστε <b>Watch</b> επάνω και μετά <b>Custom</b>.", s3: "Επιλέξτε <b>Releases</b> και πατήστε <b>Apply</b>.", note: "Δεν έρχεται email; Ενεργοποιήστε το email για το <b>Watching</b> στις {a}ρυθμίσεις ειδοποιήσεων του GitHub{/a}. Για διακοπή, επιλέξτε ξανά <b>Watch</b> και αποεπιλέξτε το Releases.", go: "Άνοιγμα GitHub", discord: "Δεν έχετε λογαριασμό GitHub; Οι νέες εκδόσεις ανακοινώνονται και στο Discord μας.", join: "Σύνδεση στο Discord" },
	fil: { open: "I-email Ako sa Bagong Release", title: "Makatanggap ng email sa bawat release", lead: "GitHub ang nagpapadala ng email, kaya kailangan mo ng libreng GitHub account. Hindi kailanman nakikita ng site na ito ang address mo.", s1: "Buksan ang N2UGS page sa GitHub at mag-sign in.", s2: "Pindutin ang <b>Watch</b> sa itaas, saka <b>Custom</b>.", s3: "I-check ang <b>Releases</b> at pindutin ang <b>Apply</b>.", note: "Walang email? I-on ang email para sa <b>Watching</b> sa iyong {a}GitHub notification settings{/a}. Para itigil, piliin muli ang <b>Watch</b> at alisin ang check sa Releases.", go: "Buksan ang GitHub", discord: "Walang GitHub account? Ipinapaalam din ang mga bagong release sa aming Discord.", join: "Sumali sa Discord" },
	ms: { open: "E-mel Saya Tentang Keluaran Baharu", title: "Terima e-mel bagi setiap keluaran", lead: "GitHub yang menghantar e-mel, jadi anda memerlukan akaun GitHub percuma. Laman ini tidak pernah melihat alamat anda.", s1: "Buka halaman N2UGS di GitHub dan log masuk.", s2: "Tekan <b>Watch</b> di bahagian atas, kemudian <b>Custom</b>.", s3: "Tandakan <b>Releases</b> dan tekan <b>Apply</b>.", note: "Tiada e-mel? Hidupkan e-mel untuk <b>Watching</b> dalam {a}tetapan pemberitahuan GitHub{/a} anda. Untuk berhenti, pilih <b>Watch</b> semula dan nyahtanda Releases.", go: "Buka GitHub", discord: "Tiada akaun GitHub? Keluaran baharu juga diumumkan di Discord kami.", join: "Sertai Discord" },
};
const M = NOTIFY[lang] || NOTIFY.en;
const REPO = "https://github.com/einsteine77/n2ugs-cps";
const DISCORD = "https://discord.gg/dTmbPCrXvA";

let seen = null;
try {
	seen = localStorage.getItem(KEY);
} catch {
	// no storage: the window shows on each visit until closed, which is acceptable
}

function el(tag, attrs = {}, ...kids) {
	const n = document.createElement(tag);
	for (const [k, v] of Object.entries(attrs)) n.setAttribute(k, v);
	n.append(...kids.filter((k) => k != null));
	return n;
}
const list = (items) => el("ul", {}, ...items.map((t) => el("li", {}, t)));

const out = (cls, href, text) => el("a", { class: cls, href, target: "_blank", rel: "noopener" }, text);

// Our own strings above, never a visitor's: <b>word</b> and {a}link{/a} made into elements
function rich(text) {
	return text.split(/(<b>.*?<\/b>|\{a\}.*?\{\/a\})/).filter(Boolean).map((t) =>
		t.startsWith("<b>") ? el("b", {}, t.slice(3, -4)) :
		t.startsWith("{a}") ? out("", "https://github.com/settings/notifications", t.slice(3, -4)) : t);
}

function showNotify() {
	const dlg = el("dialog", { class: "whatsnew wn-notify", "aria-labelledby": "nt-title" });
	const x = el("button", { type: "button", class: "wn-x", "aria-label": T.dismiss }, "×");
	const close = el("button", { type: "button", class: "btn" }, T.dismiss);
	for (const b of [x, close]) b.addEventListener("click", () => dlg.close());
	const go = out("btn btn-primary", REPO, `${M.go} ↗`);
	dlg.append(
		el("header", { class: "wn-head" },
			el("span", { class: "wn-mark", "aria-hidden": "true" }),
			el("div", {}, el("h2", { id: "nt-title" }, M.title)),
			x),
		el("p", {}, M.lead),
		el("ol", {}, ...[M.s1, M.s2, M.s3].map((t) => el("li", {}, ...rich(t)))),
		el("p", { class: "small muted" }, ...rich(M.note)),
		el("p", { class: "small" }, `${M.discord} `, out("", DISCORD, M.join)),
		el("footer", { class: "wn-foot" }, close, go));
	dlg.addEventListener("close", () => dlg.remove());
	body.append(dlg);
	dlg.showModal();
	go.focus();
}

for (const b of document.querySelectorAll("[data-notify]")) {
	b.hidden = false;
	b.addEventListener("click", showNotify);
}

function show(rel) {
	const txt = rel[lang] || rel.en;
	const dlg = el("dialog", { class: "whatsnew", "aria-labelledby": "wn-title" });
	const done = () => {
		try {
			localStorage.setItem(KEY, rel.id);
		} catch {
			// not kept
		}
		dlg.close();
	};
	const close = el("button", { type: "button", class: "btn btn-primary" }, T.close);
	close.addEventListener("click", done);
	const x = el("button", { type: "button", class: "wn-x", "aria-label": T.dismiss }, "×");
	x.addEventListener("click", done);
	const mail = el("button", { type: "button", class: "wn-mail" }, M.open);
	mail.addEventListener("click", showNotify);
	dlg.append(
		el("header", { class: "wn-head" },
			el("span", { class: "wn-mark", "aria-hidden": "true" }),
			el("div", {},
				el("p", { class: "wn-kicker" }, T.heading),
				el("h2", { id: "wn-title" }, txt.title)),
			x),
		el("p", { class: "wn-chips" },
			el("span", { class: "wn-chip" }, `${T.fw} `, el("code", {}, rel.firmware)),
			el("span", { class: "wn-chip" }, `${T.cps} `, el("code", {}, rel.cps))),
		el("div", { class: "wn-cols" },
			el("section", {}, el("h3", {}, T.radio), list(txt.firmware)),
			txt.cps?.length ? el("section", {}, el("h3", {}, T.editor), list(txt.cps)) : null),	// a firmware-only release has none
		txt.note ? el("p", { class: "notice wn-note" }, txt.note) : null,
		el("footer", { class: "wn-foot" },
			el("a", { href: `${home}index.html#update-title` }, T.how),
			mail,
			el("a", { class: "btn", href: `${home}flash/index.html` }, T.flash),
			close));
	dlg.addEventListener("cancel", done);
	dlg.addEventListener("close", () => dlg.remove());
	body.append(dlg);
	dlg.showModal();
	close.focus();
}

fetch(`${root}data/changes.json`, { cache: "no-cache" })
	.then((r) => (r.ok ? r.json() : null))
	.then((d) => {
		const rel = d?.releases?.[0];
		if (!rel) return;
		for (const b of document.querySelectorAll("[data-whatsnew]")) {
			b.hidden = false;
			b.addEventListener("click", () => show(rel));
		}
		if (seen !== rel.id) show(rel);
	})
	.catch(() => {});	// offline with no cached copy: nothing to show
