#pragma once

#include <string.h>

// Keep the UI's text table compact for the console build. Untranslated strings
// deliberately fall back to the existing Italian UI text.
struct UiTextEntry {
	const char* it;
	const char* en;
	const char* pt;
	const char* es;
	const char* pl;
	const char* de;
};

inline const char* UiText(const char* source, const char* language) {
	static const UiTextEntry entries[] = {
		{ "Home", "Home", "Início", "Inicio", "Strona główna", "Start" },
		{ "La mia libreria", "My Library", "Minha biblioteca", "Mi biblioteca", "Moja biblioteka", "Meine Bibliothek" },
		{ "Catalogo", "Catalog", "Catálogo", "Catálogo", "Katalog", "Katalog" },
		{ "Tutti i giochi", "All games", "Todos os jogos", "Todos los juegos", "Wszystkie gry", "Alle Spiele" },
		{ "Tutti i giochi (A-Z)", "All games (A-Z)", "Todos os jogos (A-Z)", "Todos los juegos (A-Z)", "Wszystkie gry (A-Z)", "Alle Spiele (A-Z)" },
		{ "Impostazioni", "Settings", "Configurações", "Ajustes", "Ustawienia", "Einstellungen" },
		{ "Continua a giocare", "Continue playing", "Continuar jogando", "Seguir jugando", "Kontynuuj grę", "Weiterspielen" },
		{ "Tutti i giochi (A-Z)", "All games (A-Z)", "Todos os jogos (A-Z)", "Todos los juegos (A-Z)", "Wszystkie gry (A-Z)", "Alle Spiele (A-Z)" },
		{ "Cerca nella libreria", "Search My Library", "Buscar na biblioteca", "Buscar en mi biblioteca", "Szukaj w bibliotece", "Bibliothek durchsuchen" },
		{ "Cerca tutti i giochi", "Search all games", "Buscar todos os jogos", "Buscar todos los juegos", "Szukaj we wszystkich grach", "Alle Spiele durchsuchen" },
		{ "Chi sta giocando?", "Who's playing?", "Quem está jogando?", "¿Quién está jugando?", "Kto gra?", "Wer spielt?" },
		{ "Seleziona il tuo profilo Amazon Luna per salvare progressi e preferiti.", "Choose your Amazon Luna profile to save progress and favorites.", "Escolha seu perfil Amazon Luna para salvar o progresso e os favoritos.", "Elige tu perfil de Amazon Luna para guardar el progreso y tus favoritos.", "Wybierz profil Amazon Luna, aby zapisywać postępy i ulubione.", "Wähle dein Amazon-Luna-Profil für Spielstände und Favoriten." },
		{ "Giocatore", "Player", "Jogador", "Jugador", "Gracz", "Spieler" },
		{ "PROFILO", "PROFILE", "PERFIL", "PERFIL", "PROFIL", "PROFIL" },
		{ "Seleziona profilo", "Select profile", "Selecionar perfil", "Elegir perfil", "Wybierz profil", "Profil auswählen" },
		{ "Gioca", "Play", "Jogar", "Jugar", "Graj", "Spielen" },
		{ "Altre info", "More info", "Mais informações", "Más información", "Więcej informacji", "Mehr Infos" },
		{ "GIOCA / PLAY", "PLAY", "JOGAR", "JUGAR", "GRAJ", "SPIELEN" },
		{ "RIPRENDI", "RESUME", "RETOMAR", "REANUDAR", "WZNÓW", "FORTSETZEN" },
		{ "+ La mia lista", "+ My Library", "+ Minha biblioteca", "+ Mi biblioteca", "+ Moja biblioteka", "+ Meine Bibliothek" },
		{ "In lista", "In My Library", "Na biblioteca", "En mi biblioteca", "W bibliotece", "In der Bibliothek" },
		{ "Valuta", "Rate", "Avaliar", "Valorar", "Oceń", "Bewerten" },
		{ "Piaciuto", "Liked", "Curtido", "Me gusta", "Polubiono", "Gefällt mir" },
		{ "Panoramica", "Overview", "Visão geral", "Información", "Przegląd", "Übersicht" },
		{ "Screenshot & Video", "Screenshots & Video", "Capturas e vídeo", "Capturas y vídeo", "Zrzuty ekranu i wideo", "Screenshots & Video" },
		{ "Titoli Simili", "Similar games", "Jogos semelhantes", "Juegos similares", "Podobne gry", "Ähnliche Spiele" },
		{ "Indietro a Libreria", "Back to My Library", "Voltar à biblioteca", "Volver a mi biblioteca", "Wróć do biblioteki", "Zur Bibliothek" },
		{ "Pronto per il gioco", "Ready to play", "Pronto para jogar", "Listo para jugar", "Gotowa do gry", "Spielbereit" },
		{ "Ultimo avvio", "Last played", "Última vez", "Última vez", "Ostatnio grano", "Zuletzt gespielt" },
		{ "Sviluppatore", "Developer", "Desenvolvedor", "Desarrollador", "Producent", "Entwickler" },
		{ "Editore", "Publisher", "Distribuidora", "Distribuidor", "Wydawca", "Publisher" },
		{ "Nessun risultato", "No results", "Nenhum resultado", "Sin resultados", "Brak wyników", "Keine Ergebnisse" },
		{ "Settings", "Settings", "Configurações", "Ajustes", "Ustawienia", "Einstellungen" },
		{ "Risoluzione", "Resolution", "Resolução", "Resolución", "Rozdzielczość", "Auflösung" },
		{ "Frame rate", "Frame rate", "Taxa de quadros", "Frecuencia de fotogramas", "Liczba klatek", "Bildrate" },
		{ "Max bitrate", "Max bitrate", "Bitrate máxima", "Bitrate máxima", "Maksymalna przepływność", "Maximale Bitrate" },
		{ "Server", "Server", "Servidor", "Servidor", "Serwer", "Server" },
		{ "Ping", "Ping", "Ping", "Ping", "Ping", "Ping" },
		{ "Account", "Account", "Conta", "Cuenta", "Konto", "Konto" },
		{ "System", "System", "Sistema", "Sistema", "System", "System" },
		{ "Stream", "Stream", "Transmissão", "Transmisión", "Streaming", "Stream" },
		{ "Decoder", "Decoder", "Decodificador", "Decodificador", "Dekoder", "Decoder" },
		{ "Quality, rate & region", "Quality, rate & region", "Qualidade, taxa e região", "Calidad, velocidad y región", "Jakość, klatki i region", "Qualität, Bildrate & Region" },
		{ "Speed & picture quality", "Speed & picture quality", "Velocidade e qualidade de imagem", "Velocidad y calidad de imagen", "Szybkość i jakość obrazu", "Geschwindigkeit & Bildqualität" },
		{ "Profile, language & library", "Profile, language & library", "Perfil, idioma e biblioteca", "Perfil, idioma y biblioteca", "Profil, język i biblioteka", "Profil, Sprache & Bibliothek" },
		{ "Updates, logging & proxy", "Updates, logging & proxy", "Atualizações, registros e proxy", "Actualizaciones, registros y proxy", "Aktualizacje, logi i proxy", "Updates, Protokollierung & Proxy" },
		{ "Language", "Language", "Idioma", "Idioma", "Język", "Sprache" },
		{ "Anteprime trailer automatiche", "Automatic trailer previews", "Prévias automáticas de trailers", "Vistas previas automáticas de tráileres", "Automatyczne podglądy zwiastunów", "Automatische Trailer-Vorschauen" },
		{ "English", "English", "Inglês", "Inglés", "Angielski", "Englisch" },
		{ "Portuguese", "Portuguese", "Português", "Portugués", "Portugalski", "Portugiesisch" },
		{ "Spanish", "Spanish", "Espanhol", "Español", "Hiszpański", "Spanisch" },
		{ "Polish", "Polish", "Polonês", "Polaco", "Polski", "Polnisch" },
		{ "Italian", "Italian", "Italiano", "Italiano", "Włoski", "Italienisch" },
		{ "German", "German", "Alemão", "Alemán", "Niemiecki", "Deutsch" },
		{ "Categoria", "Category", "Categoria", "Categoría", "Kategoria", "Kategorie" },
		{ "CATEGORIES", "CATEGORIES", "CATEGORIAS", "CATEGORÍAS", "KATEGORIE", "KATEGORIEN" },
		{ "Choose a category, then press A", "Choose a category, then press A", "Escolha uma categoria e pressione A", "Elige una categoría y pulsa A", "Wybierz kategorię i naciśnij A", "Kategorie wählen und A drücken" },
		{ "Changes apply to the next game you start", "Changes apply to the next game you start", "As alterações valem para o próximo jogo", "Los cambios se aplican al próximo juego", "Zmiany zaczną obowiązywać w następnej grze", "Änderungen gelten ab dem nächsten Spiel" },
		{ "In primo piano", "Featured", "Em destaque", "Destacado", "Polecane", "Empfohlen" },
		{ "Consigliato", "Recommended", "Recomendado", "Recomendado", "Polecane", "Empfohlen" },
		{ "IN ESECUZIONE", "RUNNING", "EM EXECUÇÃO", "EN EJECUCIÓN", "URUCHOMIONA", "WIRD AUSGEFÜHRT" },
		{ "Resume", "Resume", "Retomar", "Reanudar", "Wznów", "Fortsetzen" },
		{ "Ready", "Ready", "Pronto", "Listo", "Gotowa", "Bereit" },
		{ "HD", "HD", "HD", "HD", "HD", "HD" },
		{ "giochi", "games", "jogos", "juegos", "gier", "Spiele" },
		{ "Action", "Action", "Ação", "Acción", "Akcja", "Action" },
		{ "Azione", "Action", "Ação", "Acción", "Akcja", "Action" },
		{ "Horror & Survival", "Horror & Survival", "Terror e sobrevivência", "Terror y supervivencia", "Horror i survival", "Horror & Survival" },
		{ "GDR / RPG", "RPG", "RPG", "RPG", "RPG", "Rollenspiele" },
		{ "Sparatutto", "Shooter", "Tiro", "Disparos", "Strzelanki", "Shooter" },
		{ "Avventura", "Adventure", "Aventura", "Aventura", "Przygodowe", "Abenteuer" },
		{ "Corse & Guida", "Racing & Driving", "Corrida e direção", "Carreras y conducción", "Wyścigi i jazda", "Rennspiele" },
		{ "Sports", "Sports", "Sport", "Deportes", "Sport", "Sport" },
		{ "Strategy", "Strategy", "Estratégia", "Estrategia", "Strategia", "Strategie" },
		{ "Simulation", "Simulation", "Simulação", "Simulación", "Symulacja", "Simulation" },
		{ "Puzzle", "Puzzle", "Quebra-cabeça", "Puzles", "Łamigłówki", "Puzzle" },
		{ "Fighting", "Fighting", "Luta", "Lucha", "Bijatyki", "Kampfspiele" },
		{ "Indie & Casual", "Indie & Casual", "Indie e casuais", "Indie y casuales", "Indie i casual", "Indie & Casual" },
		{ "RPG", "RPG", "RPG", "RPG", "RPG", "Rollenspiele" },
		{ "Fantasia", "Fantasy", "Fantasia", "Fantasía", "Fantasy", "Fantasy" },
		{ "GIOCA / PLAY", "PLAY", "JOGAR", "JUGAR", "GRAJ", "SPIELEN" },
		{ "La mia lista", "My Library", "Minha biblioteca", "Mi biblioteca", "Moja biblioteka", "Meine Bibliothek" },
		{ "No games yet", "No games yet", "Ainda não há jogos", "Aún no hay juegos", "Brak gier", "Noch keine Spiele" },
		{ "Aggiungi giochi dalla pagina del gioco con il pulsante La mia libreria.", "Add games from their game page using the My Library button.", "Adicione jogos pela página do jogo usando o botão Minha biblioteca.", "Añade juegos desde su página con el botón Mi biblioteca.", "Dodaj gry na ich stronie przyciskiem Moja biblioteka.", "Füge Spiele über ihre Seite mit der Schaltfläche Meine Bibliothek hinzu." },
		{ "Prova con un altro titolo nella ricerca.", "Try another title in search.", "Tente outro título na busca.", "Prueba con otro título.", "Spróbuj wyszukać inny tytuł.", "Versuche einen anderen Suchbegriff." },
		{ "Libreria vuota", "Library is empty", "Biblioteca vazia", "Biblioteca vacía", "Biblioteka jest pusta", "Bibliothek ist leer" },
		{ "Altri titoli", "More games", "Mais jogos", "Más juegos", "Więcej gier", "Weitere Spiele" },
		{ "Sviluppatore", "Developer", "Desenvolvedor", "Desarrollador", "Producent", "Entwickler" },
		{ "Editore", "Publisher", "Distribuidora", "Distribuidor", "Wydawca", "Publisher" },
		{ "Ultimo avvio", "Last played", "Última vez", "Última vez", "Ostatnio grano", "Zuletzt gespielt" },
		{ "Panoramica", "Overview", "Visão geral", "Información", "Przegląd", "Übersicht" },
		{ "Apply to next game", "Apply to next game", "Aplicar no próximo jogo", "Aplicar al próximo juego", "Zastosuj w następnej grze", "Für nächstes Spiel übernehmen" },
		{ "DISPONIBILE SU XLUNA", "AVAILABLE ON XLUNA", "DISPONÍVEL NA XLUNA", "DISPONIBLE EN XLUNA", "DOSTĘPNA W XLUNA", "AUF XLUNA VERFÜGBAR" },
		{ "ACCLAMATO DALLA CRITICA", "CRITICALLY ACCLAIMED", "ACLAMADO PELA CRÍTICA", "ACLAMADO POR LA CRÍTICA", "DOCENIONA PRZEZ KRYTYKÓW", "VON DER KRITIK GEFEIERT" },
		{ "IN ESECUZIONE IN CLOUD", "RUNNING IN CLOUD", "EM EXECUÇÃO NA NUVEM", "EN EJECUCIÓN EN LA NUBE", "URUCHOMIONA W CHMURZE", "LÄUFT IN DER CLOUD" },
		{ "Compatibilita", "Compatibility", "Compatibilidade", "Compatibilidad", "Zgodność", "Kompatibilität" },
		{ "Gioco", "Game", "Jogo", "Juego", "Gra", "Spiel" },
		{ "Nessuna descrizione disponibile per questo titolo.", "No description is available for this game.", "Não há descrição disponível para este jogo.", "No hay una descripción disponible para este juego.", "Brak opisu tej gry.", "Für dieses Spiel ist keine Beschreibung verfügbar." },
		{ "Mai avviato", "Never played", "Nunca jogado", "Nunca jugado", "Jeszcze nie grano", "Noch nie gespielt" },
		{ "In esecuzione", "Running", "Em execução", "En ejecución", "Uruchomiona", "Wird ausgeführt" },
		{ "Nessun titolo correlato trovato nella libreria.", "No similar games found in your library.", "Nenhum jogo semelhante na biblioteca.", "No hay juegos similares en tu biblioteca.", "Nie znaleziono podobnych gier w bibliotece.", "Keine ähnlichen Spiele in deiner Bibliothek gefunden." },
		{ "Nessuno screenshot aggiuntivo disponibile per questo gioco.", "No additional screenshots are available.", "Não há capturas adicionais disponíveis.", "No hay capturas adicionales disponibles.", "Brak dodatkowych zrzutów ekranu.", "Keine weiteren Screenshots verfügbar." },
		{ "Scegli una categoria e premi A", "Choose a category, then press A", "Escolha uma categoria e pressione A", "Elige una categoría y pulsa A", "Wybierz kategorię i naciśnij A", "Kategorie wählen und A drücken" },
		{ "Le modifiche si applicano al prossimo gioco avviato", "Changes apply to the next game you start", "As alterações valem para o próximo jogo", "Los cambios se aplican al próximo juego", "Zmiany zaczną obowiązywać w następnej grze", "Änderungen gelten ab dem nächsten Spiel" },
	};
	if (!source)
		return "";
	int lang = 0;
	if (language && !strcmp(language, "it")) lang = 0;
	else if (language && !strcmp(language, "pt")) lang = 2;
	else if (language && !strcmp(language, "es")) lang = 3;
	else if (language && !strcmp(language, "pl")) lang = 4;
	else if (language && !strcmp(language, "de")) lang = 5;
	else if (language && !strcmp(language, "en")) lang = 1;
	for (size_t i = 0; i < sizeof(entries) / sizeof(entries[0]); i++) {
		if (!strcmp(source, entries[i].it) || !strcmp(source, entries[i].en))
			return lang == 0 ? entries[i].it : lang == 1 ? entries[i].en : lang == 2 ? entries[i].pt :
				lang == 3 ? entries[i].es : lang == 4 ? entries[i].pl : entries[i].de;
	}
	return source;
}
