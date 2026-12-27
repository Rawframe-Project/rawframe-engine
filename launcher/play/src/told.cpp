#include "told.h"

#include "rawframe/result/result.h"
#include "rawframe/window/windows.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <utility>

namespace rawframe::play {

namespace {

/// `{}` stands for the log's file; the rest in `Told`'s order.
struct Words {
    std::string_view language;
    std::array<std::string_view, 5> told;
    std::string_view log;
};

constexpr std::array<Words, 12> kWords = {{
    {.language = "en",
     .told = {"The game ended because of a fault.",
              "The game's own server stopped, so the game had to end.",
              "The game could not be started.",
              "The game is still closing. Start it again in a moment.",
              "The game is running already. If you do not see it, another user of this computer may be playing it."},
     .log = "If it happens again, send this file to the maker of the game: {}"},
    {.language = "tr",
     .told = {"Oyun bir hata yüzünden kapandı.",
              "Oyunun kendi sunucusu durdu, bu yüzden oyun kapandı.",
              "Oyun başlatılamadı.",
              "Oyun hâlâ kapanıyor. Birazdan yeniden başlatın.",
              "Oyun zaten çalışıyor. Göremiyorsanız bu bilgisayarın başka bir kullanıcısı oynuyor olabilir."},
     .log = "Yeniden olursa şu dosyayı oyunun yapımcısına gönderin: {}"},
    {.language = "de",
     .told = {"Das Spiel wurde wegen eines Fehlers beendet.",
              "Der eigene Server des Spiels wurde beendet, daher musste auch das Spiel beendet werden.",
              "Das Spiel konnte nicht gestartet werden.",
              "Das Spiel wird noch beendet. Starten Sie es gleich noch einmal.",
              "Das Spiel läuft bereits. Falls Sie es nicht sehen, spielt es vielleicht ein anderer Benutzer dieses "
              "Computers."},
     .log = "Falls es wieder vorkommt, senden Sie diese Datei an den Hersteller des Spiels: {}"},
    {.language = "fr",
     .told = {"Le jeu s'est arrêté à cause d'une erreur.",
              "Le serveur du jeu s'est arrêté : le jeu a dû se fermer.",
              "Le jeu n'a pas pu démarrer.",
              "Le jeu est encore en train de se fermer. Relancez-le dans un instant.",
              "Le jeu est déjà en cours. Si vous ne le voyez pas, un autre utilisateur de cet ordinateur y joue "
              "peut-être."},
     .log = "Si cela se reproduit, envoyez ce fichier au créateur du jeu : {}"},
    {.language = "es",
     .told = {"El juego se cerró por un error.",
              "El servidor del propio juego se detuvo, así que el juego tuvo que cerrarse.",
              "No se pudo iniciar el juego.",
              "El juego todavía se está cerrando. Vuelva a iniciarlo en un momento.",
              "El juego ya se está ejecutando. Si no lo ve, puede que otro usuario de este equipo esté jugando."},
     .log = "Si vuelve a ocurrir, envíe este archivo al creador del juego: {}"},
    {.language = "it",
     .told = {"Il gioco si è chiuso a causa di un errore.",
              "Il server del gioco si è fermato, quindi il gioco si è dovuto chiudere.",
              "Non è stato possibile avviare il gioco.",
              "Il gioco si sta ancora chiudendo. Riavvialo tra un momento.",
              "Il gioco è già in esecuzione. Se non lo vedi, forse lo sta usando un altro utente di questo computer."},
     .log = "Se succede di nuovo, invia questo file al creatore del gioco: {}"},
    {.language = "pt",
     .told = {"O jogo foi encerrado por causa de um erro.",
              "O servidor do próprio jogo parou, por isso o jogo teve de ser encerrado.",
              "Não foi possível iniciar o jogo.",
              "O jogo ainda está sendo encerrado. Inicie-o novamente em um instante.",
              "O jogo já está em execução. Se você não o vê, outro usuário deste computador pode estar jogando."},
     .log = "Se acontecer de novo, envie este arquivo ao criador do jogo: {}"},
    {.language = "pl",
     .told = {"Gra zakończyła się z powodu błędu.",
              "Własny serwer gry przestał działać, więc gra musiała się zakończyć.",
              "Nie udało się uruchomić gry.",
              "Gra jeszcze się zamyka. Uruchom ją ponownie za chwilę.",
              "Gra jest już uruchomiona. Jeśli jej nie widzisz, może w nią grać inny użytkownik tego komputera."},
     .log = "Jeśli to się powtórzy, wyślij ten plik twórcy gry: {}"},
    {.language = "ru",
     .told = {"Игра завершилась из-за ошибки.",
              "Собственный сервер игры остановился, поэтому игра была закрыта.",
              "Не удалось запустить игру.",
              "Игра ещё закрывается. Запустите её снова через несколько секунд.",
              "Игра уже запущена. Если вы её не видите, возможно, в неё играет другой пользователь этого компьютера."},
     .log = "Если это повторится, отправьте этот файл создателю игры: {}"},
    {.language = "ja",
     .told =
         {"エラーのため、ゲームが終了しました。",
          "ゲームのサーバーが停止したため、ゲームを終了しました。",
          "ゲームを起動できませんでした。",
          "ゲームはまだ終了処理中です。少し待ってからもう一度起動してください。",
          "ゲームはすでに起動しています。表示されていない場合は、このコンピューターの別のユーザーがプレイしている可能性"
          "があります。"},
     .log = "また起きた場合は、このファイルをゲームの制作者に送ってください: {}"},
    {.language = "ko",
     .told = {"오류로 인해 게임이 종료되었습니다.",
              "게임의 서버가 멈춰 게임이 종료되었습니다.",
              "게임을 시작할 수 없습니다.",
              "게임이 아직 종료되는 중입니다. 잠시 후 다시 시작해 주세요.",
              "게임이 이미 실행 중입니다. 보이지 않는다면 이 컴퓨터의 다른 사용자가 플레이하고 있을 수 있습니다."},
     .log = "다시 발생하면 이 파일을 게임 제작자에게 보내 주세요: {}"},
    {.language = "zh",
     .told = {"游戏因错误而结束。",
              "游戏自带的服务器已停止，游戏已结束。",
              "无法启动游戏。",
              "游戏仍在关闭中。请稍后重新启动。",
              "游戏已在运行。如果您看不到它，可能是这台计算机的其他用户正在玩。"},
     .log = "如果再次发生，请将此文件发送给游戏制作者：{}"},
}};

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

/// What is said, in the first of `locales` it is written in.
std::string toldIn(std::string_view locales, Told told, std::string_view log, std::string_view why) {
    const Words& kSaid = wordsOf(locales);
    std::string text{kSaid.told[static_cast<std::size_t>(told)]};
    if (!log.empty()) {
        const std::size_t kAt = kSaid.log.find("{}");
        text.append("\n\n").append(kSaid.log.substr(0, kAt)).append(log).append(kSaid.log.substr(kAt + 2));
    }
    if (!why.empty()) {
        text.append("\n\n(").append(why).append(")");
    }
    return text;
}

/// Shows one message where the player's languages can be asked for, and runs no
/// further: a program that never has a window.
class Telling final : public window::Program {
public:
    Telling(window::Message message, Told told, std::string_view log, std::string_view why)
        : message_{std::move(message)}, told_{told}, log_{log}, why_{why} {
    }

    result::Status start(window::Windows& windows) override {
        message_.text = toldIn(windows.preferredLocales(), told_, log_, why_);
        shown = window::showMessage(message_).has_value();
        return {};
    }
    window::FrameOutcome frame(window::Windows&) override {
        return window::FrameOutcome::Stop;
    }
    void stop(window::Windows&, const result::Status&) override {
    }

    bool shown = false;

private:
    window::Message message_;
    Told told_;
    std::string_view log_;
    std::string_view why_;
};

} // namespace

bool tellPlayer(std::string_view title, Told told, std::string_view log, std::string_view why) {
    const bool kFault = told != Told::Closing && told != Told::Running;
    Telling telling{{.title = std::string{title},
                     .text = {},
                     .kind = kFault ? window::Message::Kind::Error : window::Message::Kind::Information},
                    told,
                    log,
                    why};
    static_cast<void>(window::run(telling, {}));
    return telling.shown;
}

} // namespace rawframe::play
