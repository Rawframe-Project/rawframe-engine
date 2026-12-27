#include "unavailable.h"

#include <algorithm>
#include <array>
#include <string>
#include <utility>

namespace rawframe::render {

namespace {

/// `{}` stands for the card, the interface, or the log's file.
struct Words {
    std::string_view language;
    std::string_view title;
    std::string_view refused;
    std::string_view lacks;
    std::string_view stopped;
    std::string_view none;
    std::string_view mend;
    std::string_view log;
};

constexpr std::array<Words, 12> kWords = {{
    {.language = "en",
     .title = "The graphics card has a problem",
     .refused = "{} could not be started, so nothing can be drawn.",
     .lacks = "{} does not have what this game needs. The card or its driver is too old.",
     .stopped = "{} stopped drawing, so the game had to end.",
     .none = "No graphics card was found that can be used. One with {} is needed.",
     .mend = "Install the newest driver from the maker of the card, restart the computer and try again.",
     .log = "If that does not help, send this file to the maker of the game: {}"},
    {.language = "tr",
     .title = "Ekran kartında bir sorun var",
     .refused = "{} başlatılamadı, bu yüzden hiçbir şey çizilemiyor.",
     .lacks = "{} bu oyunun gerektirdiği özellikleri taşımıyor. Kart ya da sürücüsü çok eski.",
     .stopped = "{} çizmeyi bıraktı, bu yüzden oyun kapandı.",
     .none = "Kullanılabilecek bir ekran kartı bulunamadı. {} destekleyen bir kart gerekiyor.",
     .mend = "Ekran kartınızın üreticisinden en yeni sürücüyü kurun, bilgisayarı yeniden başlatın ve tekrar deneyin.",
     .log = "Bu işe yaramazsa şu dosyayı oyunun yapımcısına gönderin: {}"},
    {.language = "de",
     .title = "Problem mit der Grafikkarte",
     .refused = "{} konnte nicht gestartet werden, daher kann nichts dargestellt werden.",
     .lacks = "{} bietet nicht, was dieses Spiel braucht. Die Karte oder ihr Treiber ist zu alt.",
     .stopped = "{} hat aufgehört zu zeichnen, daher musste das Spiel beendet werden.",
     .none = "Es wurde keine verwendbare Grafikkarte gefunden. Benötigt wird eine mit {}.",
     .mend = "Installieren Sie den neuesten Treiber des Kartenherstellers, starten Sie den Computer neu und "
             "versuchen Sie es noch einmal.",
     .log = "Falls das nicht hilft, senden Sie diese Datei an den Hersteller des Spiels: {}"},
    {.language = "fr",
     .title = "Problème avec la carte graphique",
     .refused = "{} n'a pas pu démarrer : rien ne peut être affiché.",
     .lacks = "{} n'offre pas ce dont ce jeu a besoin. La carte ou son pilote est trop ancien.",
     .stopped = "{} a cessé d'afficher l'image : le jeu a dû s'arrêter.",
     .none = "Aucune carte graphique utilisable n'a été trouvée. Il en faut une compatible avec {}.",
     .mend = "Installez le pilote le plus récent du fabricant de la carte, redémarrez l'ordinateur et réessayez.",
     .log = "Si cela ne suffit pas, envoyez ce fichier au créateur du jeu : {}"},
    {.language = "es",
     .title = "Problema con la tarjeta gráfica",
     .refused = "No se pudo iniciar {}, así que no se puede mostrar nada.",
     .lacks = "{} no tiene lo que este juego necesita. La tarjeta o su controlador son demasiado antiguos.",
     .stopped = "{} dejó de mostrar la imagen, así que el juego tuvo que cerrarse.",
     .none = "No se encontró ninguna tarjeta gráfica utilizable. Se necesita una compatible con {}.",
     .mend = "Instale el controlador más reciente del fabricante de la tarjeta, reinicie el equipo e inténtelo de "
             "nuevo.",
     .log = "Si no funciona, envíe este archivo al creador del juego: {}"},
    {.language = "pt",
     .title = "Problema com a placa de vídeo",
     .refused = "Não foi possível iniciar {}, por isso nada pode ser exibido.",
     .lacks = "{} não tem o que este jogo precisa. A placa ou o driver é antigo demais.",
     .stopped = "{} parou de exibir a imagem, por isso o jogo teve de ser encerrado.",
     .none = "Nenhuma placa de vídeo utilizável foi encontrada. É necessária uma compatível com {}.",
     .mend = "Instale o driver mais recente do fabricante da placa, reinicie o computador e tente novamente.",
     .log = "Se isso não ajudar, envie este arquivo ao criador do jogo: {}"},
    {.language = "it",
     .title = "Problema con la scheda grafica",
     .refused = "Impossibile avviare {}: non è possibile mostrare nulla.",
     .lacks = "{} non ha ciò che serve a questo gioco. La scheda o il suo driver è troppo vecchio.",
     .stopped = "{} ha smesso di mostrare l'immagine: il gioco si è dovuto chiudere.",
     .none = "Non è stata trovata alcuna scheda grafica utilizzabile. Ne serve una compatibile con {}.",
     .mend = "Installa il driver più recente del produttore della scheda, riavvia il computer e riprova.",
     .log = "Se non basta, invia questo file all'autore del gioco: {}"},
    {.language = "pl",
     .title = "Problem z kartą graficzną",
     .refused = "Nie udało się uruchomić: {}. Nic nie może zostać wyświetlone.",
     .lacks = "{} nie ma tego, czego wymaga ta gra. Karta lub jej sterownik są zbyt stare.",
     .stopped = "Karta graficzna przestała wyświetlać obraz ({}), więc gra musiała się zakończyć.",
     .none = "Nie znaleziono karty graficznej, której można użyć. Potrzebna jest karta obsługująca {}.",
     .mend = "Zainstaluj najnowszy sterownik producenta karty, uruchom ponownie komputer i spróbuj jeszcze raz.",
     .log = "Jeśli to nie pomoże, wyślij ten plik twórcy gry: {}"},
    {.language = "ru",
     .title = "Проблема с видеокартой",
     .refused = "Не удалось запустить {}, поэтому изображение вывести нельзя.",
     .lacks = "{} не поддерживает то, что нужно этой игре. Видеокарта или её драйвер слишком старые.",
     .stopped = "Видеокарта перестала выводить изображение ({}), поэтому игра была закрыта.",
     .none = "Подходящая видеокарта не найдена. Нужна видеокарта с поддержкой {}.",
     .mend = "Установите новейший драйвер от производителя видеокарты, перезагрузите компьютер и попробуйте снова.",
     .log = "Если это не поможет, отправьте этот файл создателю игры: {}"},
    {.language = "ja",
     .title = "グラフィックカードに問題があります",
     .refused = "{} を起動できなかったため、何も表示できません。",
     .lacks = "{} には、このゲームに必要な機能がありません。カードまたはドライバーが古すぎます。",
     .stopped = "{} が描画できなくなったため、ゲームを終了しました。",
     .none = "使用できるグラフィックカードが見つかりませんでした。{} に対応したものが必要です。",
     .mend =
         "カードのメーカーから最新のドライバーをインストールし、コンピューターを再起動して、もう一度お試しください。",
     .log = "それでも解決しない場合は、次のファイルをゲームの制作者に送ってください: {}"},
    {.language = "ko",
     .title = "그래픽 카드에 문제가 있습니다",
     .refused = "{}을(를) 시작할 수 없어 아무것도 표시할 수 없습니다.",
     .lacks = "{}에는 이 게임에 필요한 기능이 없습니다. 카드 또는 드라이버가 너무 오래되었습니다.",
     .stopped = "{}이(가) 화면을 그릴 수 없게 되어 게임이 종료되었습니다.",
     .none = "사용할 수 있는 그래픽 카드를 찾지 못했습니다. {}을(를) 지원하는 카드가 필요합니다.",
     .mend = "카드 제조사의 최신 드라이버를 설치하고 컴퓨터를 다시 시작한 후 다시 시도해 주세요.",
     .log = "그래도 해결되지 않으면 이 파일을 게임 제작자에게 보내 주세요: {}"},
    {.language = "zh",
     .title = "显卡出现问题",
     .refused = "无法启动 {}，因此无法显示任何画面。",
     .lacks = "{} 不具备此游戏所需的功能。显卡或其驱动程序版本过旧。",
     .stopped = "{} 无法继续显示画面，游戏已结束。",
     .none = "未找到可用的显卡。需要支持 {} 的显卡。",
     .mend = "请安装显卡制造商提供的最新驱动程序，重新启动计算机，然后重试。",
     .log = "如果仍然无法解决，请将此文件发送给游戏制作者：{}"},
}};

/// What a build draws through, as a card's box names it.
constexpr std::string_view kVulkan = "Vulkan 1.3";
#if defined(_WIN32)
constexpr std::string_view kInterface = "Direct3D 12";
#elif defined(__APPLE__)
constexpr std::string_view kInterface = "Metal";
#else
constexpr std::string_view kInterface = kVulkan;
#endif

const Words& wordsOf(std::string_view locales) noexcept {
    while (!locales.empty()) {
        const std::string_view kTag = locales.substr(0, locales.find(','));
        locales.remove_prefix(std::min(locales.size(), kTag.size() + 1));
        // The traditional script is not the one written here.
        const bool kOther = kTag.contains("Hant") || kTag == "zh-TW" || kTag == "zh-HK" || kTag == "zh-MO";
        const auto kFound = std::ranges::find(kWords, kTag.substr(0, kTag.find('-')), &Words::language);
        if (kFound != kWords.end() && !kOther) {
            return *kFound;
        }
    }
    return kWords.front();
}

std::string filled(std::string_view words, std::string_view with) {
    const std::size_t kAt = words.find("{}");
    return std::string{words.substr(0, kAt)}.append(with).append(words.substr(kAt + 2));
}

} // namespace

window::Message messageOf(const Unavailable& unavailable, std::string_view locales) {
    const Words& kSaid = wordsOf(locales);
    std::string text = unavailable.card.empty() ? filled(kSaid.none, unavailable.vulkan ? kVulkan : kInterface)
                                                : filled(unavailable.stopped ? kSaid.stopped
                                                         : unavailable.lacks ? kSaid.lacks
                                                                             : kSaid.refused,
                                                         unavailable.card);
    // Apple's drivers come with its system alone.
#if !defined(__APPLE__)
    text.append("\n\n").append(kSaid.mend);
#endif
    if (!unavailable.log.empty()) {
        text.append("\n\n").append(filled(kSaid.log, unavailable.log));
    }
    if (!unavailable.why.empty()) {
        text.append("\n\n(").append(unavailable.why);
        if (!unavailable.driver.empty()) {
            text.append("; driver ").append(unavailable.driver);
        }
        text.append(")");
    }
    return {.title = std::string{kSaid.title}, .text = std::move(text), .kind = window::Message::Kind::Error};
}

} // namespace rawframe::render
