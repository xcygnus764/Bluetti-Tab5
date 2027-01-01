# -*- coding: utf-8 -*-
"""Settings guide (Display Plus / M5Stack Tab5): every settings page as a table.

    python scripts/make_settings_guide.py
"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import make_guides as G
from reportlab.lib import colors
from reportlab.lib.styles import ParagraphStyle
from reportlab.lib.units import mm
from reportlab.platypus import SimpleDocTemplate, Paragraph, Spacer, Table, TableStyle, KeepTogether

HEAD, SUB, ALT = colors.HexColor('#0f7b8a'), colors.HexColor('#17303f'), colors.HexColor('#eef5f8')
def st(n, size, lead, col): return ParagraphStyle(n, fontName=G.FONT, fontSize=size, leading=lead, textColor=col, wordWrap='CJK')
H = st('sh', 13, 17, colors.white); W = st('sw', 8, 12, G.MUTED); TH = st('sth', 9, 12, colors.white)
TD = st('std', 9, 13, G.INK); T = st('st', 20, 26, G.INK)

PAGES = [
 ('設定（トップメニュー）', '本体サイドバーの「設定」。上から順に並びます。', [
  ('寄付者コード', '寄付していただいた方専用のコードを入力すると、起動時の寄付画面が表示されなくなります。未入力のときだけ一番上に表示されます。'),
  ('ネットワーク', 'Wi-Fi、テザリング、サイレントSiri、BTスピーカーとボイスSiri などの通信設定（サブメニューあり）。'),
  ('画面と音', '明るさ・音量・画面の色・スリープ・夜間減光など（サブメニューあり）。'),
  ('BLUETTI', '号機のパスワード、USB 接続、CoreS3 サブユニットの登録。'),
  ('時計と保存', '時刻合わせ、外気温、SD カード、設定のバックアップ／復元。'),
  ('電源・サポート', 'Tab5 本体の充電、省電力、ニックネーム、ログ送信、アップデーター。'),
  ('ファームウェア更新', '本体を最新版に更新します（Wi-Fi）。新版があるとオレンジ表示。'),
  ('IPアドレスを隠す', 'ステータスバーの IP を顔文字で伏せ字に。スクリーンショットを見せるときに便利。タップで表示／非表示。')]),
 ('画面と音', '設定 → 画面と音', [
  ('画面の明るさ', 'スライダーで調整。明るさの切り替えが有効なときは「明るい場所での画面の明るさ」になります。'),
  ('操作音の音量', 'タップ音などの音量（0 で消音）。'),
  ('音声案内の音量', 'ずんだもん音声案内の音量（有効なときだけ表示）。'),
  ('画面オフ', '無操作で画面を暗くするまでの時間。タッチで復帰。'),
  ('タッチの感度', '専用画面へ。いつものタップを5回覚えさせ、触れる強さ（指の当たる面積と圧）で反応を決めます。標準は 40%。押している時間も選べます。'),
  ('夜間減光', '専用画面へ。減光する時間帯と、そのときの暗さを設定。'),
  ('画面の色', '配色テーマの切り替え。'),
  ('明るさの切り替え', '専用画面へ。カメラで周りの明るさを見て、画面の明るさを自動で切り替えます。')]),
 ('ネットワーク', '設定 → ネットワーク', [
  ('Wi-Fi・テザリング', 'サブメニューへ。自宅／スマホの Wi-Fi、テザリング、ネットの中継など。'),
  ('USB ドングルの使い道', 'サブメニューへ。USB-A の Bluetooth ドングルの役割。サイレントSiri を使っている間は表示されません。'),
  ('サイレントSiri', 'サブメニューへ。声を出さずに Siri に頼み、iPhone のインターネット共有を切り替えます。'),
  ('BTスピーカーとボイスSiri', 'サブメニューへ。Bluetooth スピーカーと、CarPlay 中のインターネット共有オン。'),
  ('TAPO', 'TP-Link の Tapo のプラグや電球を、Tab5 から直接操作します（クラウド不要）。Tapo アプリと同じアカウントを登録します。消費電力（W）と今日の電力量（kWh）も出ます（対応機種）。'),
  ('Display Plus Home', 'iPad やタブレットで見る大画面の QR コード。寄付の合計が3,000円以上の方への、お礼の機能です。はじめに「Homeコード」を入力します。「外からも見る」で、外出先から見るための Display Plus Gate（試作）を CoreS3 に書き込めます。'),
  ('ホームページ', 'ホームページの QR コードを表示。スマホのカメラで読み取ると、ガイドや書き込みページ、サポートを開けます。'),
  ('この Tab5 の番号', '同じ場所に2台以上あるとき、区別のための番号。'),
  ('今すぐ再起動', '番号を変えたときに表示。押すと新しい番号になります。'),
  ('ほかの Tab5・stick と連携', 'ほかの Tab5 や StickS3 と Bluetooth で直接つなぎます（Wi-Fi 不要）。'),
  ('声で操作', 'Tab5 に話して操作する設定（音声ガイドを参照）。'),
  ('ブラウザ', 'スマホのブラウザで操作するための画面。')]),
 ('┗ Wi-Fi・テザリング', '設定 → ネットワーク → Wi-Fi・テザリング', [
  ('自宅の Wi-Fi', '自宅ルーターを選んでパスワードを入力。'),
  ('モバイルルーター', '持ち運ぶルーターの Wi-Fi を選んでパスワードを入力。自宅の次、スマホより先に使います。'),
  ('スマホの Wi-Fi', 'スマホのテザリングを選んでパスワードを入力。'),
  ('BT テザリング / USB テザリング', 'iPhone のネットを Bluetooth（または USB-A のケーブル）で使います。'),
  ('家の Wi-Fi へ', 'スマホの Wi-Fi から離れ、今すぐ自宅の Wi-Fi に接続。'),
  ('iPhone は USB と Wi-Fi のどちらを先に', 'iPhone をケーブルでつないでいるとき、どちらを先に使うか。'),
  ('Wi-Fi の切り替え', '自宅かスマホか、使う接続を選びます（次の表）。'),
  ('ネットの中継', 'ほかの機器が Tab5 を通してインターネットを使います。')]),
 ('┗ Wi-Fi の切り替え', '設定 → ネットワーク → Wi-Fi・テザリング → Wi-Fi の切り替え（どれか1つを選択）', [
  ('自宅優先', '自宅の Wi-Fi があればそれ、なければスマホ。'),
  ('自動（自宅を優先）', 'サイレントSiri を使うとき：自宅があれば自宅、なければ Siri に頼んでスマホを起こします。'),
  ('スマホ優先', 'スマホがあればスマホ、なければ自宅の Wi-Fi。'),
  ('自宅固定', 'いつも自宅の Wi-Fi を使います。'),
  ('モバイルルーター固定', 'いつもモバイルルーターを使います。'),
  ('スマホ固定', 'いつもスマホのテザリングを使います。'),
  ('マルチホーミング（Wi-Fi＋BT）', 'Wi-Fi と iPhone の Bluetooth を同時に使います（USB ドングルが必要）。')]),
 ('┗ USB ドングルの使い道', '設定 → ネットワーク → USB ドングルの使い道（どれか1つを選択）', [
  ('両方', 'iPhone のネットと BLUETTI の接続を同時に使います。'),
  ('ネット専用', 'iPhone のネットだけに使います。BLUETTI は Tab5 本体につなぎます。'),
  ('BLUETTI 専用', 'BLUETTI を最大8台分、追加でつなぎます。BT テザリングは使いません。')]),
 ('┗ サイレントSiri', '設定 → ネットワーク → サイレントSiri', [
  ('サイレントSiriを使う', 'ドングルを、Siri に頼む専用にします。Bluetooth 経由のネットは使いません。'),
  ('iPhone とのペアリング', '最初に1回だけ。iPhone に Tab5 を登録します。'),
  ('Siri を呼ぶ', 'サイレントSiri を使わないとき用。録音した声を iPhone に聞かせます。先に bluetti.local/voice で録音が必要。'),
  ('自動で Siri を呼ぶ', 'ネットがないとき、自動で Siri に頼みます。サイレントSiri なら昼も夜も無音です。'),
  ('家に着いたら共有をオフ', '自宅の Wi-Fi に1分つながったら、共有のオフを Siri に頼みます。'),
  ('共有をオン / 共有をオフ', '今すぐ Siri に頼みます。'),
  ('USB MIC TEST', '開発用の試験です。ふつうは使いません。')]),
 ('┗ BTスピーカーとボイスSiri', '設定 → ネットワーク → BTスピーカーとボイスSiri（USB の Bluetooth ドングルが必要）', [
  ('スピーカー', 'スピーカーを探して登録します。つながっていれば「接続中」と出ます。登録の削除と、音量の確認・変更（－／＋）もここから。音量は、教えてくれないスピーカーもあります。'),
  ('「ヘイSiri」の録音', 'iPhone に声を登録した本人が「ヘイSiri」とだけ録音します。続きは機械の声が話します。続きまでの間も変えられます。'),
  ('CarPlay中に自動で共有オン', 'サイレントSiri で頼めなかったときだけ、録音をスピーカーから流します（続けて最大3回）。サイレントSiri の「サイレントSiriを使う」と「自動で Siri を呼ぶ」もオンにしてください。'),
  ('「ヘイSiri」のときの音量', '流す間だけ、スピーカーの音量をこの大きさまで上げ、終わったら戻します。はじめは「変えない」。'),
  ('今すぐ流す', '録音をその場で流して試します。'),
  ('音声案内もスピーカーから', '「ACオン」などの声をスピーカーから流します。つながっていないときは Tab5 から。'),
  ('スピーカーを眠らせない', '自動で電源が切れるのを防ぎます。「無音 4秒」「無音 0.5秒」は4分ごとに無音を再生、「接続だけ」はつなぐだけ、「低い音」は聞こえにくい低い音を流します。スピーカーの電池は減ります。'),
  ('サイレントSiri', 'サイレントSiri のページへ。'),
  ('くわしい設定', '音の出口（Tab5／イヤホン端子／Bluetooth スピーカー）、声の調整、待ち時間。')]),
 ('BLUETTI', '設定 → BLUETTI', [
  ('号機のパスワード', '全号機で共通の Bluetooth パスワード。設定すると、以後はパスワードを聞かれずに接続します。'),
  ('USB で BLUETTI 接続', 'USB-A の Bluetooth ドングルで BLUETTI につなぎます（試験）。'),
  ('CoreS3 サブユニット', 'CoreS3 の子機を登録・連携。プログラムの書き込みもここから。'),
  ('stick の照明', 'StickS3 に外部照明用のプログラムを書き込みます。')]),
 ('時計と保存', '設定 → 時計と保存', [
  ('時計', '時刻合わせ（スマホのブラウザからも設定できます）。'),
  ('外気温', '郵便番号を登録して、自宅の外気温を表示。'),
  ('SD カード', 'SD カードの中の記録などを見ます。'),
  ('今すぐ保存', '設定と号機の情報を SD カードに保存。'),
  ('元に戻す', '長押しで SD カードから設定を戻して再起動。')]),
 ('電源・サポート', '設定 → 電源・サポート（トップメニューで長押しすると、ログを開発者へ送信）', [
  ('Tab5 の充電', 'Tab5 本体の充電オン／オフ（長押しで切り替え）。'),
  ('省電力', '消費電力を抑えるモード。'),
  ('ニックネーム', 'ログを送るときの名前。はじめて使うときに入力します。'),
  ('ログの自動送信', '週に1回と、異常な再起動のあとに、ログを開発者へ送ります。送るもの・送らないものは画面で確かめられます。以前から使っている方は、ここから参加できます。'),
  ('診断とログ', 'レジスタ調査・フレームログなど（開発用）。'),
  ('START UPDATER', 'SD カードからの更新／USB カードリーダー／通常起動を選ぶ画面へ。')]),
]

def main():
    w = G.CONTENT_W
    story = [Paragraph('Display Plus 設定ガイド', T), Paragraph('M5Stack Tab5 ／ 本体の設定メニューの一覧と説明です。', W),
             Paragraph(G.esc(G.FW_LINE_VER), W), Spacer(0, 8)]
    for title, where, rows in PAGES:
        bar = Table([[Paragraph(G.esc(title), H)]], colWidths=[w])
        bar.setStyle(TableStyle([('BACKGROUND', (0, 0), (-1, -1), HEAD), ('TOPPADDING', (0, 0), (-1, -1), 5), ('BOTTOMPADDING', (0, 0), (-1, -1), 6), ('LEFTPADDING', (0, 0), (-1, -1), 9)]))
        d = [[Paragraph('項目', TH), Paragraph('説明', TH)]] + [[Paragraph(G.esc(a), TD), Paragraph(G.esc(b), TD)] for a, b in rows]
        t = Table(d, colWidths=[52 * mm, w - 52 * mm], repeatRows=1)
        t.setStyle(TableStyle([('BACKGROUND', (0, 0), (-1, 0), SUB), ('ROWBACKGROUNDS', (0, 1), (-1, -1), [colors.white, ALT]), ('GRID', (0, 0), (-1, -1), 0.4, G.RULE),
                               ('VALIGN', (0, 0), (-1, -1), 'TOP'), ('TOPPADDING', (0, 0), (-1, -1), 4), ('BOTTOMPADDING', (0, 0), (-1, -1), 5)]))
        story.append(KeepTogether([bar, Spacer(0, 3), Paragraph(G.esc(where), W), Spacer(0, 3), t, Spacer(0, 10)]))
    story.append(Paragraph('※ 機種やつないでいるもの、版によって、表示される項目は増減します。非公式ツールです。BLUETTI 社・M5Stack 社とは関係ありません。', W))
    def foot(c, d):
        c.setFont(G.FONT, 7.6); c.setFillColor(G.MUTED); c.drawString(G.MARGIN, 9 * mm, 'Display Plus — 設定ガイド'); c.drawRightString(G.PAGE_W - G.MARGIN, 9 * mm, str(d.page))
    out = os.path.join(G.ROOT, 'BLUETTI-Tab5-settings-guide.pdf')
    SimpleDocTemplate(out, pagesize=G.A4, leftMargin=G.MARGIN, rightMargin=G.MARGIN, topMargin=14 * mm, bottomMargin=15 * mm, title='Display Plus 設定ガイド').build(story, onFirstPage=foot, onLaterPages=foot)
    print('wrote', out)

if __name__ == '__main__':
    main()
