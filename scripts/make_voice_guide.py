# -*- coding: utf-8 -*-
"""
Voice guide with screen pictures (Display Plus / M5Stack Tab5).

声で操作する「音声入力」と、結果を読み上げる「音声案内」の詳しい手順書。
make_easy_visual の Screen クラス（本体画面を自分で描く）と make_guides の
build_guide を再利用する。

    python scripts/make_voice_guide.py [out.pdf]
"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import make_guides as G
import make_easy_visual as E
from make_easy_visual import Screen, pic, marks_list, voicesiri
from reportlab.lib.units import mm
from reportlab.platypus import Spacer, Paragraph

FW_VER = "fw 2026-12-30.221607（リリース版）"

CYAN, SKY, LIGHT, DIM, GREEN, AMBER = E.CYAN, E.SKY, E.LIGHT, E.DIM, E.GREEN, E.AMBER


def voicecmd():
    """The SETUP -> VOICE COMMAND (マイク) screen."""
    sc = Screen()
    sc.status()
    sc.sidebar(1, 'SETUP')
    sc.text(250, 56, 'VOICE COMMAND', 48, CYAN)
    sc.text(250, 128, 'Ready.  SPEAK is at the bottom left.', 28, GREEN)
    sc.text(250, 170, 'Groq   ...a1b2', 26, DIM)
    # key setup: URL + QR placeholder
    sc.text(250, 240, 'スマホで同じ Wi-Fi から:', 24, LIGHT, font=G.FONT)
    sc.text(250, 274, 'http://192.168.10.3/mic', 28, GREEN)
    sc.rect(250, 318, 150, 150, '#ffffff', '#ffffff', r=4)
    sc.text(325, 384, 'QR', 36, '#0b0f17', 'middle')
    # right column panels
    sc.rect(640, 150, 600, 100, '#0A3A2A', GREEN, sw=2)
    sc.text(660, 162, 'CALL BY NAME', 28, GREEN)
    sc.text(660, 202, 'アイリス', 28, SKY, font=G.FONT)
    sc.text(1220, 186, 'ON', 28, GREEN, 'end')
    sc.rect(640, 280, 600, 80, '#0A3A2A', GREEN, sw=2)
    sc.text(660, 302, '音声案内', 28, GREEN, font=G.FONT)
    sc.text(1220, 302, 'ON', 28, GREEN, 'end')
    # sensitivity / test
    sc.text(660, 404, 'Fit now', 20, DIM)
    sc.text(660, 430, '0', 40, LIGHT)
    sc.text(800, 404, 'Called from', 20, DIM)
    sc.text(870, 430, '3', 40, GREEN)
    sc.btn(1070, 410, 170, 56, 'TEST', CYAN, 26, '#082630')
    # SPEAK button, bottom-left
    sc.rect(16, 600, 178, 104, '#06261B', GREEN, sw=2)
    sc.text(105, 636, 'SPEAK', 32, GREEN, 'middle')
    # marks
    sc.mark(232, 142, 1); sc.mark(232, 288, 2); sc.mark(624, 200, 3)
    sc.mark(624, 320, 4); sc.mark(1052, 438, 5); sc.mark(10, 652, 6)
    return sc


def micpage():
    """The /mic key page as seen on a phone (simple form sketch)."""
    w = G.CONTENT_W
    from reportlab.graphics.shapes import Drawing, Rect, String
    from reportlab.lib import colors
    s = w / 820.0
    h = 500 * s
    d = Drawing(w, h)

    def R(x, y, ww, hh, f, st, r=8, sw=1.2):
        d.add(Rect(x * s, h - (y + hh) * s, ww * s, hh * s, rx=r * s, ry=r * s,
                   fillColor=colors.HexColor(f) if f else None,
                   strokeColor=colors.HexColor(st) if st else None, strokeWidth=sw if st else 0))

    def T(x, y, t, size, col, a='start', font=G.FONT):
        d.add(String(x * s, h - (y + size * 0.8) * s, t, fontName=font, fontSize=size * s,
                     fillColor=colors.HexColor(col), textAnchor=a))

    R(0, 0, 820, 500, '#111826', '#24505f', r=12)
    T(30, 24, 'Tab5 に話して操作', 30, '#e6f2f0')
    T(30, 70, 'キー：登録済み', 22, '#5fd38a')
    T(30, 120, '1. キーを作る（Groq・無料）', 24, '#9fd4df')
    T(30, 156, 'console.groq.com/keys → Create API Key → gsk_...', 20, '#8fd0ff')
    T(30, 206, '2. ここに貼る（最大3つ・予備は別アカウント）', 24, '#9fd4df')
    for i, (lab, cur) in enumerate([('キー1（メイン）', '現在：Groq …a1b2'),
                                    ('キー2（予備）', '現在：未登録'),
                                    ('キー3（予備）', '現在：未登録')]):
        y = 250 + i * 72
        T(30, y, lab + '   ' + cur, 20, '#e6f2f0')
        R(30, y + 26, 560, 36, '#0b1420', '#3a5565', r=6)
        T(42, y + 34, 'gsk_...', 18, '#6f8794')
        R(610, y + 24, 110, 40, '#06261b', '#3ef0a8', r=8)
        T(665, y + 34, '登録', 20, '#3ef0a8', 'middle')
    return d


def body():
    B = []
    def h(t, need=0): B.append(('h', t, need))
    def p(t): B.append(('p', t))
    def b(l): B.append(('b', l))
    def c(t, x): B.append(('c', t, x))
    def tbl(head, rows, cols): B.append(('t', head, rows, cols))

    h('1. この機能でできること')
    b(['Tab5 本体のマイクに日本語で話しかけて、号機の AC / DC 切り替え・明るさ・残量の読み上げなどを操作できます（音声入力）。',
       '操作の結果を、日本語の声（VOICEVOX：ずんだもん）で読み上げます（音声案内）。',
       '「話す」ボタンを押して話す方法と、ウェイクワード（初期は「アイリス」）を呼んで、ボタンを押さずに話す方法があります。',
       'ウェイクワードの聞き取りは Tab5 の中だけで行い、外に出ません。話した「指示の文」だけを音声認識サービスに送って文字にします。'])
    c('必要なもの', 'Wi-Fi 接続（iPhone のテザリングなど。Tab5 を Wi-Fi につなぐ方法は、かんたんガイド10章・上級者向けガイド13章）と、音声認識サービスのキー（下記）。音声案内だけなら、キーは不要です。')

    h('2. キーを作る（Groq・無料）')
    p('声を文字にするために、音声認識サービスのキーを1つ用意します。Groq は無料で、クレジットカードも不要です。')
    b(['スマホか PC のブラウザで https://console.groq.com/keys を開きます。',
       'メール等で登録（サインアップ）します。',
       '「Create API Key」を押して、できたキー（gsk_ で始まる文字列）をコピーします。'])
    c('OpenAI のキーも使えます', 'OpenAI のキー（sk- で始まる文字列・有料）でも動きます。Groq は whisper-large-v3-turbo、OpenAI は gpt-4o-mini-transcribe を使います。')

    h('3. キーを登録する（/mic ページ）', 120 * mm)
    p('キーは Tab5 の設定画面からではなく、スマホのブラウザで登録します（キーは Tab5 の中だけに保存され、画面には二度と表示されません）。')
    b(['Tab5 を Wi-Fi につなぎます（ステータスバーに IP アドレスが出ます）。',
       'SETUP の「VOICE COMMAND（マイク）」画面に出る QR コードを読むか、同じ Wi-Fi のスマホで http://（Tab5 の IP アドレス）/mic を開きます。',
       'キー1（メイン）の欄に gsk_... を貼って「登録」を押します。左下に「話す（SPEAK）」が出れば成功です。'])
    raw = ('raw', lambda: [Spacer(0, 2), micpage(), Spacer(0, 6)])
    B.append(raw)
    c('予備のキーは別アカウントで（最大3つ）', '無料枠の上限に当たると、Tab5 が自動で次のキーに切り替えて続けます。予備のキー2・キー3は、それぞれ別のアカウントで作ってください（同じアカウントの2本目は一緒に止まります）。「入れ替える」で差し替え、「消す」で削除できます。')

    h('4. VOICE COMMAND（マイク）画面の見方', 150 * mm)
    B.append(('raw', lambda: [pic(voicecmd(), '図はイメージです。'),
                 marks_list([(1, '「Ready. SPEAK is at the bottom left.」と、使っているキー（Groq ...末尾4文字）。キーが未登録のときは、登録をうながすメッセージが出ます。'),
                             (2, 'キー登録の入口。QR を読むか、http://（Tab5 の IP）/mic をスマホで開きます（3章）。'),
                             (3, 'CALL BY NAME：名前で呼んで話すかどうかのオン／オフ。下にウェイクワード（初期は「アイリス」）。オンにすると、名前を呼んでから話せます。'),
                             (4, '音声案内：結果の読み上げ（ずんだもん）のオン／オフ。'),
                             (5, 'TEST と感度：機械の声で名前を言わせて、呼ばれやすさ（Called from）を調整します。反応しにくい・しすぎるときに使います。'),
                             (6, 'SPEAK（話す）ボタン：押して話します（画面左下）。')])]))

    h('5. 話し方')
    p('① 「話す（SPEAK）」ボタンで話す')
    b(['画面左下の SPEAK を押して、ピッと鳴ったら続けて指示を話します（例：「1号機のACを切って」）。',
       '数秒の声だけが音声認識サービスに送られ、文字にして実行します。結果は音声案内で読み上げます。'])
    p('② ウェイクワード（アイリス）で、押さずに話す')
    b(['VOICE COMMAND 画面で「CALL BY NAME」をオンにします。',
       'ウェイクワード（初期は「アイリス」）を呼び、少し待って指示を話します（例：「アイリス」…「明るさ5」）。',
       'ウェイクワードの聞き取りは Tab5 の中だけで行い、外には出ません。'])
    c('アイリスの聞き取りモデルについて', 'ウェイクワードのモデルは、Tab5 が GitHub から自動でダウンロードして本体に保存します（1回だけ・要 Wi-Fi）。うまく取れないときは、画面の RETRY で取り直せます。大きなファームウェア更新のあとは、保存場所が変わるため、もう一度ダウンロードが必要になることがあります。')

    h('6. 使えるコマンド', 150 * mm)
    tbl(['話す言葉（例）', '動作'], [
        ['1号機のACを切って / 2号機のACをオン', '号機を指定して AC を切り替え。'],
        ['DCをオン / DCをオフ', '表示中（または指定した号機）の DC を切り替え。'],
        ['全部のACをオフ / 全部のDCをオン', '登録した全号機をまとめて切り替え。'],
        ['残量は', '表示中の号機の残量・残り Wh・AC/DC の状態を読み上げ。'],
        ['明るさ5 / 照明を消して', '外部照明の明るさ（0〜10、0 で消灯。Grove - MOSFET 接続時）。'],
        ['今何時', '現在時刻を読み上げ（例：午後 7時（ななじ）43分です）。'],
        ['気温', '外の気温を読み上げ（天気予報から。/weather で地域を登録）。'],
        ['テザリングをオン', 'iPhone のインターネット共有を、サイレントSiri でオンに（8章）。'],
        ['iPhoneはどこ', 'iPhone を探す（音を鳴らす）補助。'],
        ['スクリーンショット', '今の画面を SD カードに保存。'],
    ], [58, 116])
    p('※ 号機を言わないときは、今表示している号機を操作します。言い回しは多少ちがっても、意味が同じなら通じます。')

    h('7. 音声案内（読み上げ）')
    b(['操作の結果や残量などを、日本語の声（VOICEVOX：ずんだもん）で読み上げます。',
       'VOICE COMMAND 画面の「音声案内」でオン／オフします。',
       '音量は SETUP の「音声案内の音量」で、操作音（ビープ）とは別に調整できます。',
       'Bluetooth スピーカーから流すこともできます。スピーカーを登録し（8章）、「音声案内もスピーカーから」をオンにします。声の前に約1.5秒の間があります。つながっていないときは Tab5 から話します。'])
    c('クレジット', '音声案内の声は VOICEVOX：ずんだもん を使用しています。')

    h('8. サイレントSiri と ボイスSiri（インターネット共有をオンに）', 165 * mm)
    p('USB の Bluetooth ドングル（エレコム LBT-UAN06C2 で確認）を USB-A に挿すと、Tab5 が iPhone の Siri に頼んで、インターネット共有をオンにします。設定 → ネットワーク の中に、2つのページがあります。')
    tbl(['ページ', '頼み方と、使う場面'], [
        ['サイレントSiri', 'Bluetooth で無音のまま頼みます。ふだんはこちら。iPhone はロックしたままで使えます。'],
        ['BTスピーカーとボイスSiri', 'Bluetooth スピーカーから「ヘイSiri」を流して、iPhone のマイクに聞かせます。サイレントSiri が使えない CarPlay 中のためのものです。'],
    ], [50, 124])
    B.append(('raw', lambda: [pic(voicesiri(), 'BTスピーカーとボイスSiri のページ。図はイメージです。'),
                 marks_list([(1, 'スピーカー：ペアリング待ちにしたスピーカーを探して登録します。'),
                             (2, '「ヘイSiri」の録音：iPhone に声を登録した本人が、「ヘイSiri」とだけ録音します。続きの「インターネット共有をオンにして」は機械の声が話します。'),
                             (3, 'CarPlay中に自動で共有オン：サイレントSiri で頼めなかったときだけ、自動で流します（続けて最大3回）。サイレントSiri のページの「サイレントSiriを使う」「自動で Siri を呼ぶ」もオンにしておきます。'),
                             (4, '今すぐ流す：スピーカーを iPhone の近くに置いて、反応するか試します。'),
                             (5, '音声案内もスピーカーから：音声案内の声を、このスピーカーから流します。'),
                             (6, 'スピーカーを眠らせない：約2分ごとにごく小さい音を流し、節電で電源が切れるのを防ぎます。スピーカーの電池は減ります。')])]))

    h('9. プライバシー（声とキーの扱い）')
    b(['ウェイクワード（名前）の聞き取りは Tab5 の中だけで行い、外には出ません。名前以外の会話も送られず、残りません。',
       '「話す」や名前のあとに話した「指示の文（数秒）」だけを、音声認識サービスに送って文字にします。声も文字も Tab5 には残しません。',
       '録音した「ヘイSiri」は SD カードの VOICE フォルダーにだけ残り、ログや設定のバックアップには入りません。',
       'キーは Tab5 の中だけに保存し、ログや設定のバックアップには入りません。キーは他の人に見せないでください。',
       '登録は、自宅やテザリングなど自分の Wi-Fi で行ってください。'])

    h('10. 困ったとき')
    tbl(['症状', '対処'], [
        ['左下に SPEAK（話す）が出ない', 'キーが未登録です。/mic ページでキー1を登録してください（2・3章）。'],
        ['「無料枠の上限」で止まる', '予備のキー（別アカウント）をキー2・3に登録しておくと、自動で切り替わって続きます。'],
        ['うまく聞き取れない', '静かな場所で、はっきり短く話します。号機番号や「オン・オフ」をはっきり言うと通りやすいです。'],
        ['アイリスが反応しない／しすぎる', 'VOICE COMMAND 画面の TEST と感度（Called from）で調整します。反応しないときは RETRY でモデルを取り直します。'],
        ['大きな更新のあと、アイリスが消えた', 'モデルの保存場所が変わったためです。RETRY（または Wi-Fi 接続後の自動取得）でもう一度ダウンロードしてください。'],
        ['ボイスSiri に反応しない', 'スピーカーを iPhone に近づける。音が割れない音量にする。静かな場所で「ヘイSiri」を録音し直す。iPhone は伏せずに置く。'],
        ['スピーカーから声の頭が切れる', 'スピーカーが眠っています。「スピーカーを眠らせない」をオンにするか、給電したまま使ってください。'],
        ['音声案内が鳴らない', 'VOICE COMMAND 画面の「音声案内」をオン、SETUP の「音声案内の音量」を上げてください。'],
        ['Wi-Fi が必要と出る', '声を文字にするのと /mic の登録に Wi-Fi が要ります。WI-FI 画面で接続してください（音声案内だけなら不要）。'],
    ], [52, 122])

    h('11. 注意事項とクレジット')
    b(['このプログラムは非公式のものです。BLUETTI 社・M5Stack 社とは関係ありません。使用は自己責任でお願いします。',
       '音声認識は Groq / OpenAI のサービスを使います。各サービスの利用規約に従ってください。',
       '音声案内の声：VOICEVOX：ずんだもん。ウェイクワードの聞き取りは ESP-SR（WakeNet）。'])
    return B


def main():
    out = sys.argv[1] if len(sys.argv) > 1 and sys.argv[1].endswith('.pdf') else os.path.join(G.ROOT, 'BLUETTI-Tab5-voice-guide.pdf')
    blocks = body()
    orig = G.render_blocks
    G.render_blocks = E.render  # reuse the easy-guide renderer (handles 'raw' and CondPageBreak)
    try:
        G.build_guide(out, '音声ガイド（音声入力・音声案内）', '音声ガイド',
                      'Tab5 本体のマイクで声で操作する「音声入力」と、結果を読み上げる「音声案内」の詳しい手順書です。',
                      [('p', 'キーの作り方・登録、話し方、使えるコマンド、プライバシーまでをまとめています。')],
                      FW_VER + ' ／ 非公式ツールです。BLUETTI 社・M5Stack 社とは関係ありません。',
                      blocks)
    finally:
        G.render_blocks = orig


if __name__ == '__main__':
    main()
