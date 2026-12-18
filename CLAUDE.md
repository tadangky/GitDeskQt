# Quy tắc làm việc cho GitDesk Qt

## Đề xuất commit message sau khi sửa xong

Mỗi khi hoàn thành một lượt sửa code (trước khi báo cáo kết quả cho người dùng):

1. Chạy `git status --short` và `git diff` (cả `git diff --cached` nếu có file đã stage) để xem
   **toàn bộ** thay đổi chưa commit, kể cả file mới (`??`). Không chỉ dựa vào những gì nhớ là đã sửa.
2. Viết một commit message phù hợp với đúng các thay đổi đó, đặt ở cuối câu trả lời trong khối code
   để người dùng copy được.
3. **Không tự commit hay push.** Chỉ commit/push khi người dùng yêu cầu rõ ràng.
4. Nếu không có thay đổi nào chưa commit thì nói ngắn gọn là không có gì để commit.

### Định dạng commit message

Theo phong cách các commit đã có trong repo:

- Viết bằng **tiếng Anh**.
- Dòng tiêu đề: thể mệnh lệnh / mô tả ngắn (`Add …`, `Fix …`, `Show …`), tối đa ~72 ký tự,
  không có dấu chấm cuối.
- Một dòng trống, rồi danh sách gạch đầu dòng `- …` mô tả từng thay đổi **người dùng nhìn thấy được**
  hoặc thay đổi quan trọng (build, dependency, bảo mật). Xuống dòng ở ~72 ký tự.
- Gộp các sửa nhỏ liên quan vào một gạch đầu dòng; không liệt kê tên từng file trừ khi cần.
- Nếu thay đổi gồm nhiều việc không liên quan, đề xuất tách thành nhiều commit và chỉ rõ file nào
  thuộc commit nào.
- Khi chính Claude thực hiện commit (theo yêu cầu), thêm dòng cuối:
  `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`

Ví dụ:

```
Show images as before/after previews

- PNG, JPEG, GIF, BMP, ICO, WebP, TIFF and SVG files are shown as
  pictures instead of binary diffs
- Link Qt Svg; add qt6-svg packages to the Linux build instructions
```

### Kiểm tra trước khi đề xuất

- Cảnh báo nếu trong các file chưa commit có thứ không nên đưa lên git: thư mục `build/`,
  file chứa token/mật khẩu, file cấu hình cá nhân, file tạm.
- Không đưa email hay thông tin cá nhân của người dùng vào commit message.
