# GitDesk Qt

[English](README.md) | **Tiếng Việt**

Git client gọn nhẹ viết bằng C++ / Qt 6 Widgets, chạy trên **Windows và Linux** (macOS cũng build được).
Mọi thao tác đều gọi `git` CLI bất đồng bộ qua `QProcess`, nên giao diện không bao giờ bị treo.
RAM khi mở một repo: khoảng 45–50 MB.

## Build trên Windows (Qt 6.12 MinGW tại C:\Qt)

```
build.bat
```

Kết quả: `build\GitDeskQt.exe`. Script đã chạy windeployqt, nên copy cả thư mục `build` đi đâu cũng chạy được.

Để tạo bộ cài, cài [Inno Setup 6](https://jrsoftware.org/isdl.php) rồi chạy `build-installer.bat`.
Script build app và tạo `dist\GitDeskQt-<version>-setup.exe`; bộ cài mặc định cài cho người dùng hiện tại
(không cần quyền admin), có mục trong Start menu và trình gỡ cài đặt.

## Build trên Linux

Cần Qt **≥ 6.4**, CMake, trình biên dịch C++17 và git.

```bash
# Ubuntu 24.04+ / Debian 12+
sudo apt install build-essential cmake ninja-build qt6-base-dev qt6-svg-dev git qtkeychain-qt6-dev
# Fedora
sudo dnf install gcc-c++ cmake ninja-build qt6-qtbase-devel qt6-qtsvg-devel git qtkeychain-qt6-devel
# Arch
sudo pacman -S base-devel cmake ninja qt6-base qt6-svg git qtkeychain-qt6

chmod +x build.sh
./build.sh
./build-linux/GitDeskQt

# (tuỳ chọn) cài vào hệ thống + thêm vào menu ứng dụng
sudo cmake --install build-linux
```

Nếu distro chỉ có Qt cũ hơn 6.4 (vd. Ubuntu 22.04), cài Qt bằng Qt Online Installer rồi chạy:
`QT_DIR=~/Qt/6.12.0/gcc_64 ./build.sh`

Trên Linux, "Open in terminal" thử lần lượt `$TERMINAL`, x-terminal-emulator, gnome-terminal, konsole,
xfce4-terminal, kitty, alacritty, tilix, xterm. File mới bị discard được đưa vào Trash của desktop.

Nếu không có gói QtKeychain, CMake tự tải QtKeychain 0.14.0 (kiểm tra SHA-256 cố định) rồi build;
khi đó cần thêm `pkg-config` và libsecret (`libsecret-1-dev`). Trên Windows việc này tự động ở lần `build.bat` đầu tiên.

## Test

`tests/tst_operations.cpp` điều khiển cửa sổ chính thật trên các repo tạm (một remote bare trên
máy và hai bản clone), rồi kiểm tra kết quả bằng git: commit, commit từng dòng, amend, undo,
push/publish, fetch/pull (kể cả khi hai nhánh rẽ hướng), tag, nhánh, xung đột merge, cherry-pick,
rebase, revert, stash, discard, force push và chuyển repo. Test cũng đo mọi hộp thoại nó mở để tìm
chữ bị cắt và lưu ảnh chụp các hộp thoại đó.

```
cmake -S . -B build-tests -G Ninja -DGITDESK_BUILD_TESTS=ON
cmake --build build-tests --target GitDeskQtTests
set QT_QPA_PLATFORM=offscreen& set QT_QPA_FONTDIR=C:\Windows\Fonts& build-tests\GitDeskQtTests.exe
```

Cài đặt, git config và HOME được chuyển sang thư mục tạm; không đụng tới dữ liệu của bạn.

## Tính năng

- Thanh trên cùng: chọn repository / branch (popup có ô lọc), nút đồng bộ thông minh. Popup branch chia hai nhóm:
  branch local (kèm branch remote đang theo dõi, hoặc "local only") và branch remote chưa có ở máy; chọn branch
  remote sẽ tạo branch local tương ứng.
  Nút đồng bộ hiện việc cần làm tiếp: Add remote / Publish branch / Pull ↓n / Push ↑n / Fetch, kèm "Last fetched …"
- Tab **Changes**: file thay đổi kèm checkbox, commit chỉ những file được chọn (Ctrl+Enter),
  discard (file mới vào Trash/Recycle Bin), thêm vào .gitignore
- Tab **History**: 500 commit gần nhất, xem file và diff từng commit, copy SHA, revert, tạo branch từ commit
  **View → Date format** chọn cách hiện ngày giờ của commit: mẫu có sẵn hoặc tự nhập (ví dụ `dd/MM/yyyy HH:mm`)
- Diff có hai chế độ **Unified** và **Split** (hai cột song song). Chuyển bằng nút trên đầu khung diff
  hoặc Ctrl+Shift+D. Chế độ Split ghép cặp dòng bị xóa với dòng được thêm và tô đậm phần thay đổi
  trong dòng. Khung diff có số dòng cũ/mới và tổng số dòng +/−.
  **Wrap long lines** (nút Options trên đầu khung diff, menu View, hoặc Alt+Z) tự xuống dòng để thấy hết dòng dài,
  dùng được ở cả hai chế độ.
- Branch: chuyển, tạo, xóa, merge, checkout branch remote; stash / pop. Để xóa branch local: mở popup chọn branch rồi
  chuột phải vào branch, hoặc dùng **Delete branch…** trong popup hay menu Branch (không xóa được branch đang đứng)
- **Checkout một commit**: History → chuột phải → Check out this commit… đưa file về đúng commit đó, không nằm trên branch
  nào. Chọn branch ở phía trên để quay lại; nếu đã commit thêm, app nhắc tạo branch trước khi rời đi
- **Xem file theo thư mục** (nút thư mục phía trên danh sách, hoặc View → Group files by folder): cây thư mục
  thu gọn được như IDE, có checkbox cho từng thư mục
- **Changelist** (như Android Studio): chia thay đổi thành nhiều danh sách có tên (chuột phải file → Move to
  changelist → New changelist…), kéo file từ danh sách này sang danh sách khác, tick cả danh sách để chỉ commit
  danh sách đó ("Commit only this changelist" còn điền sẵn tiêu đề commit). Thay đổi mới vào danh sách *active*.
  Lưu trên máy theo từng repo, không ghi gì vào repo
- **Xem ảnh**: file PNG, JPEG, GIF, BMP, ICO, WebP, TIFF và SVG hiển thị thành hình, bản trước và sau đặt cạnh nhau
- **History**: message, tác giả, ngày, branch/tag, SHA (có nút Copy) và commit cha của commit đang chọn hiện trong
  khung kéo giãn được phía trên phần thay đổi; các dòng tiêu đề của git (`diff --git`, `index`, `---`, `+++`) được ẩn
- **Commit từng dòng**: bấm vào số dòng (hoặc dòng tiêu đề hunk) trong diff để bỏ dòng đó ra khỏi commit; file
  khi đó có checkbox "một phần". Dùng được ở cả chế độ unified và split, cho file bị sửa.
- **Amend** commit cuối (ô tick phía trên nút Commit, hoặc History → chuột phải commit trên cùng) và **undo**
  commit cuối (thay đổi và message quay lại ô commit); cả hai đều cảnh báo nếu commit đã được push
- **Tìm trong diff**: F3, hoặc Ctrl+F khi đang ở trong khung diff (ở chỗ khác Ctrl+F là tìm commit). Enter / Shift+Enter
  tới kết quả sau / trước, Esc để đóng
- **Tô màu cú pháp** trong diff cho các ngôn ngữ phổ biến, theo tên file (tắt ở Options → Syntax colors)
- **File patch**: chuột phải vào file thay đổi, changelist hoặc commit → Save as patch…; Repository → Apply patch… cho xem
  trước nội dung, rồi chỉ sửa file hoặc tạo lại các commit kèm message và tác giả. Patch không khớp thì không file nào bị đổi
- **Tag**: tạo tag (thường hoặc có chú thích) từ History, hiện thành nhãn; push hoặc xóa tag; push tất cả tag
- **Cherry-pick** commit từ branch khác (Branch → Cherry-pick from branch…, tick chọn commit trong danh sách)
- **Rebase** branch hiện tại lên branch khác (Branch → Rebase current branch onto…) và **force push with lease**
- **Conflict**: khi đang merge, rebase, cherry-pick hoặc revert, một banner hiện trạng thái với các nút
  Continue / Skip / Abort; file bị conflict hiển thị cả hai phía (song song ở chế độ split) và giải quyết bằng
  menu chuột phải: lấy bản của tôi, lấy bản đến, hoặc đánh dấu đã xử lý sau khi tự sửa
- **Merge editor**: nhấp đúp vào file xung đột (hoặc chuột phải → Merge…) để mở ba cột: bản của bạn, kết quả (sửa
  được) và bản đang nhập vào. Với từng xung đột, chọn một bên, cả hai, không bên nào hoặc tự gõ; khi đã xử lý hết thì
  lưu và đánh dấu đã giải quyết. Dùng cho file văn bản UTF-8 có kiểu xuống dòng đồng nhất
- **Đồ thị nhánh**: danh sách trong History hiển thị nhánh hiện tại, tất cả nhánh hoặc một nhánh bất kỳ, có đường màu
  ở chỗ rẽ và gộp nhánh (View → Show branch graph in History). **Filter…** lọc theo tác giả, ngày, thư mục hoặc file
- **Tìm commit theo nội dung code**: **Filter… → Code** liệt kê các commit thêm hoặc bỏ một đoạn chữ (`git log -S`, không
  phân biệt hoa thường). Git phải đọc mọi thay đổi, nên với repo lớn hãy thêm đường dẫn hoặc ngày
- **File history** và **Annotate** (chuột phải vào file trong Changes hoặc trong một commit): mọi commit đã sửa file, kể
  cả khi file đổi tên, và ai sửa từng dòng lần cuối; diff của commit đó hiện bên dưới, "Before this commit" để lùi tiếp
- **Lấy lại một file** như tại commit bất kỳ, hoặc ngay trước commit đó (chuột phải vào file trong commit)
- **Sửa commit cũ** (History → chuột phải): sửa message, bỏ commit, squash, kéo để đổi thứ tự, hoặc reset nhánh
  (soft / mixed / hard, thay đổi chưa commit được cất vào stash trước). Commit đã push thì hỏi lại trước
- **Cherry-pick từ History**: hiển thị nhánh khác trong danh sách, chọn commit rồi chuột phải
- **Xem trước khi push**: hiện các commit và thay đổi sắp được push (tắt ở Repository → Show commits before pushing)
- Theme Sáng / Tối / Theo hệ thống (View → Theme), thanh tiêu đề Windows đổi màu theo
- **Tài khoản GitHub / GitLab** (File → Accounts…), kể cả GitHub Enterprise / GitLab tự host.
  Đăng nhập mà git đã lưu (ví dụ qua Git Credential Manager) được tự nhận cho github.com, gitlab.com và các server
  GitHub / GitLab của những repo trong danh sách. Với server khác, thêm tài khoản và để trống ô token.
  Cũng có thể kết nối bằng personal access token. Token nhập tay chỉ được lưu trong kho mật khẩu của hệ điều hành (Windows Credential Manager,
  Secret Service / KWallet, macOS Keychain) qua QtKeychain và được dùng cho clone / fetch / pull / push qua HTTPS
  tới host đó. Có tài khoản thì chọn được repo để clone, publish repo local (tạo repo trên server, thêm `origin`,
  push), mở repo trên trình duyệt (Ctrl+Shift+G) và tạo pull / merge request cho branch hiện tại (Ctrl+R).
- **Tên và email cho commit**: khi repo chưa có, app gợi ý tên/email của một repo khác trong danh sách trên cùng server,
  hoặc của tài khoản GitHub / GitLab; bấm đồng ý thì lưu cho riêng repo đó rồi commit tiếp
- Chỉnh git config cho cả máy (File → Git settings for this computer…, Ctrl+,) và cho từng repo
  (Repository → Repository git settings…): tên/email, line ending, kiểu pull và mọi key khác
- Tự refresh khi cửa sổ được focus lại hoặc khi đổi tab (F5 để refresh tay)

## Dữ liệu được lưu ở đâu

Danh sách repo, repo mở gần nhất, theme và bố cục cửa sổ được lưu trong một file INI:

- Windows: `%APPDATA%\GitDeskQt\GitDesk Qt.ini`
- Linux: `~/.config/GitDeskQt/GitDesk Qt.ini`

File → Open app settings folder mở thư mục này. Đặt biến môi trường `GITDESK_CONFIG_DIR` để dùng thư mục khác (tiện khi test).

## Hạn chế

- Pull / merge request được tạo và review trên trình duyệt; chưa có danh sách PR trong app.
- Host không có token nhập trong app thì dùng credential helper của git (Git Credential Manager, SSH key…).
- Chưa tách được một commit; đoạn có merge commit thì không đổi thứ tự, sửa hoặc bỏ commit được.
- Chọn từng dòng chỉ dùng cho file bị sửa (không áp dụng cho file mới, file bị xóa, file đổi tên) và không dùng khi đang merge.
- Màu cú pháp do một bộ quét nhỏ có sẵn trong app (comment, chuỗi, số, từ khóa), không phân tích cú pháp đầy đủ. Annotate và
  merge editor chưa có màu.

## Ghi chú bảo mật

- Token không bao giờ nằm trong file settings, biến môi trường hay dòng lệnh. Khi git cần đăng nhập vào host đã
  kết nối, git chạy chính file exe này làm `GIT_ASKPASS`; nó đọc token từ kho mật khẩu và chỉ trả lời cho URL
  `https://` đúng host đó.
- Đăng nhập do git lưu được hỏi lại từ credential helper của git mỗi lần cần và không bị sao chép; file settings
  chỉ giữ tên tài khoản. Xóa tài khoản này trong app không xóa đăng nhập của git.
- Gọi API chỉ tới `https://<host của tài khoản>` và không đi theo redirect sang host khác.
- Mở file script / file chạy được trong repo sẽ hỏi xác nhận trước.
- Như mọi git client, mở một repo là chạy git trong đó: chỉ thêm thư mục bạn tin tưởng
  (`.git/config` và hook của repo có thể chạy lệnh).

## Cấu trúc

| File | Vai trò |
|---|---|
| `src/git/` | Chạy git bất đồng bộ, parse output, đọc file patch, tính đồ thị nhánh |
| `src/diff/` | Khung diff (unified và split), màu cú pháp (`Syntax.cpp`: mỗi ngôn ngữ một dòng trong bảng), xem ảnh, khung văn bản dùng cho Annotate và merge editor |
| `src/dialogs/` | Cửa sổ clone, git settings, lịch sử file, annotate, merge editor |
| `src/hosting/` | Tài khoản (QtKeychain), gọi API GitHub / GitLab, askpass và các hộp thoại liên quan |
| `src/ui/` | Theme và stylesheet, icon vẽ bằng QPainter, widget và delegate dùng chung |
| `src/mainwindow/` | Cửa sổ chính, mỗi file một mảng: `MainWindow` (bố cục, menu), `…Repositories` (mở, làm mới), `…Changes`, `…Changelists`, `…Commit`, `…History`, `…Files`, `…Rewrite`, `…Branches`, `…Conflicts`, `…Patches`, `…Remote`; `…Shared` chứa hàm dùng chung |
| `packaging/linux/` | File `.desktop` cho menu ứng dụng Linux |

Mỗi tiến trình git tốn 30–70 ms trên Windows, nên khi làm mới, app đọc vị trí của HEAD, các nhánh và tag trước, và chỉ
chạy `git log` cùng phép đếm ahead / behind khi có thứ thay đổi. F5 luôn đọc lại toàn bộ.
